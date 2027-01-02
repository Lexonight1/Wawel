#include <stdbool.h>
#include "shell_loader.h"
#include "exo_config.h"
#include "user/sdk/exo_spawn.h"

#define ELF_BUF_ADDR       USER_LOADER_BUF_VADDR
#define ELF_BUF_PAGES      4
/* The second page holds the piece of the shell's image read last, and each page of the
 * shell is filled at an address behind them all. */
#define IMAGE_PAGE_ADDR    (ELF_BUF_ADDR + ARCH_PAGE_SIZE)
#define SPAWN_WINDOW_ADDR  (ELF_BUF_ADDR + ELF_BUF_PAGES * ARCH_PAGE_SIZE)
#define SHELL_ACK_TIMEOUT_MS 5000U

static void u_strcpy(char *dst, const char *src) {
    while (*src) *dst++ = *src++;
    *dst = '\0';
}

static bool is_task_alive(cap_id_t insp_cap, exo_task_t tid) {
    struct exo_task_info list[MAX_TASKS];
    int64_t count = sys_ps(insp_cap, list, MAX_TASKS);
    if (count < 0) return false;

    for (int64_t i = 0; i < count; i++) {
        if (list[i].id == tid && list[i].state != TASK_ZOMBIE) {
            return true;
        }
    }
    return false;
}

static bool transfer_cap(cap_id_t cap, exo_task_t dest, uint16_t rights) {
    return sys_cap_transfer(dest, cap, rights) == 0;
}

#ifdef EXO_BLOCK_ASYNC_TEST
static bool async_block_test(cap_id_t disk) {
    const uint64_t cq_addr = 0x62000000ULL;
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    cap_id_t bell = sys_mailbox_create_doorbell();
    if (!frame || !bell ||
        sys_cap_bind(frame, cq_addr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_block_bind_cq(disk, (void *)cq_addr, bell) != 0) return false;
    struct block_cq *cq = (struct block_cq *)cq_addr;
    struct user_block_req req = {
        .lba = 0, .buf_vaddr = ELF_BUF_ADDR, .sector_count = 1,
    };
    /* Fill the ring without draining it. The in-flight quota may push back
     * briefly; a full ring must then refuse the next request. */
    for (uint32_t i = 0; i < BLOCK_CQ_SLOTS; i++) {
        req.caller_tag = i;
        int64_t status;
        while ((status = sys_block_submit(disk, &req)) == BLOCK_ASYNC_EAGAIN) sys_yield();
        if (status != 0) return false;
    }
    if (sys_block_submit(disk, &req) != BLOCK_ASYNC_EAGAIN) return false;
    uint64_t seen = 0;
    uint32_t count = 0;
    while (count < BLOCK_CQ_SLOTS) {
        struct block_cqe entry;
        enum block_cq_result result;
        while ((result = block_cq_pop(cq, &entry)) == BLOCK_CQ_OK) {
            if (entry.caller_tag >= BLOCK_CQ_SLOTS || entry.status || entry.bytes != 512 ||
                (seen & (1ULL << entry.caller_tag))) return false;
            seen |= 1ULL << entry.caller_tag;
            count++;
        }
        if (result != BLOCK_CQ_EMPTY || cq->dropped) return false;
        if (count == BLOCK_CQ_SLOTS) break;
        sys_mailbox_take_doorbells();
        if (__atomic_load_n(&cq->head, __ATOMIC_RELAXED) !=
            __atomic_load_n(&cq->tail, __ATOMIC_ACQUIRE)) continue;
        if (sys_mailbox_wait(false) != 0) return false;
    }
    if (seen != UINT64_MAX || ((const uint8_t *)ELF_BUF_ADDR)[510] != 0x55 ||
        ((const uint8_t *)ELF_BUF_ADDR)[511] != 0xAA) return false;
    uint8_t *data = (uint8_t *)ELF_BUF_ADDR;
    uint8_t *saved = data + 512;
    uint8_t *verify = data + 1024;
    if (sys_disk_read(disk, EXOFS_END_LBA - 1, 1, saved) != 0) return false;
    for (unsigned i = 0; i < SECTOR_SIZE; i++) data[i] = (uint8_t)(i ^ 0xA5U);
    req.lba = EXOFS_END_LBA - 1;
    req.flags = BLOCK_REQ_WRITE;
    req.caller_tag = 77;
    if (sys_block_submit(disk, &req) != 0) return false;
    for (;;) {
        struct block_cqe entry;
        enum block_cq_result result = block_cq_pop(cq, &entry);
        if (result == BLOCK_CQ_OK) {
            if (entry.caller_tag != 77 || entry.status || entry.bytes != 512) return false;
            break;
        }
        if (result != BLOCK_CQ_EMPTY) return false;
        sys_mailbox_take_doorbells();
        if (__atomic_load_n(&cq->head, __ATOMIC_RELAXED) !=
            __atomic_load_n(&cq->tail, __ATOMIC_ACQUIRE)) continue;
        if (sys_mailbox_wait(false) != 0) return false;
    }
    if (sys_disk_read(disk, EXOFS_END_LBA - 1, 1, verify) != 0) return false;
    for (unsigned i = 0; i < SECTOR_SIZE; i++)
        if (verify[i] != data[i]) return false;
    if (sys_disk_write(disk, EXOFS_END_LBA - 1, 1, saved) != 0) return false;
    req.lba = (1ULL << 28);
    req.flags = 0;
    if (sys_block_submit(disk, &req) != BLOCK_ASYNC_EINVAL) return false;
    if (sys_cap_revoke(frame) != 0 || sys_cap_revoke(bell) != 0) return false;
    return true;
}
#endif

void shell_loader_run(const struct shell_start *with) {
    /* 1. What init starts the shell with: the disk, the console input ring, a display if
     *    the machine has one (a frame of text cells and the doorbell that tells the task
     *    that shows them), the time slices nobody holds, and the right to inspect tasks. */
    cap_id_t disk_cap = with->disk, sh_ring_cap = with->ring;
    cap_id_t display_cap = with->cells, display_bell = with->bell, insp_cap = with->inspect;
    cap_id_t time_cap = with->time;
#ifdef EXO_AHCI_STAGING_TEST
    cap_id_t no_frame_cap = with->no_frame;
#endif

    /* 2. A few pages of its own at 0x61000000: its messages, what it reads, and the disk
     *    tests' buffers in their builds. */
    cap_id_t elf_caps[ELF_BUF_PAGES];
    for (int i = 0; i < ELF_BUF_PAGES; i++) {
        elf_caps[i] = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (elf_caps[i] == EXO_INVALID_CAP ||
            sys_cap_bind(elf_caps[i], ELF_BUF_ADDR + (uint64_t)i * 0x1000ULL,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            for (int j = 0; j <= i; j++) {
                if (elf_caps[j] != EXO_INVALID_CAP) sys_cap_revoke(elf_caps[j]);
            }
            return;
        }
    }

    char *log = (char *)ELF_BUF_ADDR;
#ifdef EXO_BLOCK_ASYNC_TEST
    if (!async_block_test(disk_cap)) {
        sys_print("[BLOCK ASYNC TEST] FAIL\n");
        return;
    }
    sys_print("[BLOCK ASYNC TEST] PASS\n");
#endif
#ifdef EXO_BLOCK_TEST
    uint8_t *cross_page = (uint8_t *)ELF_BUF_ADDR + 4095;
    cross_page[-1] = 0x5A;
    cross_page[1024] = 0xA5;
    if (sys_disk_read(disk_cap, 0, 2, cross_page) != 0 ||
        cross_page[510] != 0x55 || cross_page[511] != 0xAA ||
        cross_page[-1] != 0x5A || cross_page[1024] != 0xA5 ||
        sys_disk_read(disk_cap, 0x0FFFFFFF, 2, cross_page) == 0 ||
        sys_disk_write(disk_cap, 136, 1, cross_page) == 0) {
        u_strcpy(log, "[BLOCK USER TEST] FAIL\n");
        sys_print(log);
        return;
    }
    u_strcpy(log, "[BLOCK USER TEST] PASS\n");
    sys_print(log);
#ifdef EXO_AHCI_FAULT_TEST
    if (sys_disk_write(disk_cap, EXOFS_BASE_LBA, 1, cross_page) != EXO_DISK_EIO ||
        sys_disk_read(disk_cap, EXOFS_BASE_LBA, 1, cross_page) != EXO_DISK_EIO ||
        sys_disk_write(disk_cap, EXOFS_BASE_LBA, 1, cross_page) != EXO_DISK_EIO) {
        sys_print("[AHCI SYSCALL ERROR TEST] FAIL\n");
        return;
    }
    sys_print("[AHCI SYSCALL ERROR TEST] PASS\n");
    return;
#endif
#endif
#ifdef EXO_AHCI_STAGING_TEST
    const uint64_t mmio_addr = 0x63000000ULL;
    uint8_t *saved = (uint8_t *)ELF_BUF_ADDR + 8192;
    uint8_t *readback = (uint8_t *)ELF_BUF_ADDR + 12288;
    const uint8_t *code = (const uint8_t *)((uintptr_t)shell_loader_run & ~(uintptr_t)0xFFF);
    /* A read into memory that is no frame of this task's (the adapter's own), and a
     * write out of some (this task's code): neither can be pinned for the disk, so both
     * go through the kernel's own buffer. */
    if (sys_cap_bind(no_frame_cap, mmio_addr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_disk_read(disk_cap, 0, 1, (void *)(uintptr_t)mmio_addr) != 0 ||
        ((volatile uint8_t *)(uintptr_t)mmio_addr)[510] != 0x55 ||
        ((volatile uint8_t *)(uintptr_t)mmio_addr)[511] != 0xAA ||
        sys_cap_revoke(no_frame_cap) != 0 ||
        sys_disk_read(disk_cap, EXOFS_END_LBA - 1, 1, saved) != 0 ||
        sys_disk_write(disk_cap, EXOFS_END_LBA - 1, 1, code) != 0 ||
        sys_disk_read(disk_cap, EXOFS_END_LBA - 1, 1, readback) != 0) {
        sys_print("[AHCI STAGING TEST] FAIL\n");
        return;
    }
    for (unsigned i = 0; i < SECTOR_SIZE; i++) {
        if (readback[i] != code[i]) {
            sys_print("[AHCI STAGING TEST] FAIL\n");
            return;
        }
    }
    if (sys_disk_write(disk_cap, EXOFS_END_LBA - 1, 1, saved) != 0) {
        sys_print("[AHCI STAGING TEST] FAIL\n");
        return;
    }
    sys_print("[AHCI STAGING TEST] PASS\n");
#endif
    u_strcpy(log, "[shell loader] Starting shell.elf from the disk...\n");
    sys_print(log);

    /* 3. Mint unforgeable ACK token + one-shot CAP_REPLY bound to our task */
    cap_id_t ack_cap   = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    cap_id_t reply_cap = sys_cap_mint_reply();
    if (ack_cap == EXO_INVALID_CAP || reply_cap == EXO_INVALID_CAP) {
        u_strcpy(log, "[shell loader] ERROR: Failed to mint handshake capabilities!\n");
        sys_print(log);
        return;
    }

    /* 4. Start shell.elf, read off the disk a page at a time through the delegated
     *    CAP_DISK. It runs once it is given a time slice, below. */
    struct exo_sectors run;
    run.disk = disk_cap;
    run.lba = SHELL_DISK_LBA;
    run.count = SHELL_DISK_SECTORS;
    run.page = (uint8_t *)IMAGE_PAGE_ADDR;
    run.held = 0;
    struct exo_image image;
    image.read = exo_sectors_read;
    image.from = &run;
    image.size = SHELL_DISK_SECTORS * SECTOR_SIZE;
    exo_task_t shell_tid = exo_spawn(&image, SPAWN_WINDOW_ADDR, "shell.elf", EXO_OWN_IDENTITY, 0);
    if (shell_tid == 0) {
        u_strcpy(log, "[shell loader] ERROR: shell.elf cannot be read from the disk or started!\n");
        sys_print(log);
        return;
    }

    /* 5. Everything this task may still hold and spawn, but for a little it keeps, since
     *    the shell starts the programs; a time slice, without which the shell would never
     *    run; and the slices nobody holds, for the shell to hand out. The last two are
     *    made the shell's own, not put in its mailbox; it finds the second among its
     *    capabilities by type. */
    uint32_t caps = 0, tasks = 0;
    if (!exo_own_allowance(&caps, &tasks) || caps <= EXO_INIT_KEEPS_CAPS ||
        sys_allowance_give(shell_tid, caps - EXO_INIT_KEEPS_CAPS, tasks) != 0 ||
        !exo_give_time(time_cap, shell_tid) ||
        sys_cap_grant(time_cap, shell_tid, CAP_RIGHT_READ | CAP_RIGHT_GRANT) != 0) {
        u_strcpy(log, "[shell loader] ERROR: Could not give shell.elf its time!\n");
        sys_print(log);
        sys_kill(insp_cap, shell_tid);
        return;
    }

    /* 6. Atomically grant + deposit each capability into shell.elf's mailbox */
    if (!transfer_cap(sh_ring_cap, shell_tid, CAP_RIGHT_READ | CAP_RIGHT_WRITE) ||
        !transfer_cap(reply_cap,   shell_tid, CAP_RIGHT_WRITE) ||
        !transfer_cap(ack_cap,     shell_tid, CAP_RIGHT_READ | CAP_RIGHT_GRANT)) {
        u_strcpy(log, "[shell loader] ERROR: Capability delegation to shell.elf failed!\n");
        sys_print(log);
        sys_kill(insp_cap, shell_tid);
        return;
    }

    /* 7. Wait for shell.elf's _start() to return ack_cap via sys_cap_reply() */
    bool confirmed = false;
    bool shell_stopped = false;
    uint64_t deadline = exo_deadline_ms(SHELL_ACK_TIMEOUT_MS);
    while (!exo_deadline_passed(deadline)) {
        cap_id_t returned = sys_cap_recv();
        if (returned == ack_cap) {
            confirmed = true;
            break;
        }
        if (!is_task_alive(insp_cap, shell_tid)) {
            shell_stopped = true;
            break;
        }
        sys_yield();
    }

    if (!confirmed) {
        u_strcpy(log, shell_stopped
            ? "[shell loader] ERROR: shell.elf stopped before capability ACK!\n"
            : "[shell loader] ERROR: shell.elf capability ACK timed out!\n");
        sys_print(log);
        sys_kill(insp_cap, shell_tid);
        return;
    }

    sys_cap_revoke(ack_cap);

    /* 8. Forward the display if there is one, then CAP_DISK (with GRANT right so shell
     *    can delegate it to fs_server) and CAP_INSPECT. The shell tells them apart by
     *    type and stops waiting once it has the last two. */
    if ((display_cap != EXO_INVALID_CAP &&
         !transfer_cap(display_cap, shell_tid, CAP_RIGHT_READ | CAP_RIGHT_WRITE)) ||
        (display_bell != EXO_INVALID_CAP && !transfer_cap(display_bell, shell_tid, CAP_RIGHT_WRITE)) ||
        !transfer_cap(disk_cap, shell_tid, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) ||
        !transfer_cap(insp_cap, shell_tid, CAP_RIGHT_READ)) {
        u_strcpy(log, "[shell loader] ERROR: Failed to forward ExoFS capabilities!\n");
        sys_print(log);
        sys_kill(insp_cap, shell_tid);
        return;
    }


    /* 9. Clean up temporary ELF read buffer */
    for (int i = 0; i < ELF_BUF_PAGES; i++) {
        sys_cap_revoke(elf_caps[i]);
    }
}
