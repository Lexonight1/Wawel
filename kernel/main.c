#include <stdint.h>
#include "console.h"
#include "context.h"
#include "sched.h"
#include "arch_init.h"
#include "clock.h"
#include "smp.h"
#ifdef EXO_MAILBOX_TEST
#include "smp/mailbox.h"
#endif
#include "mm/pmm.h"
#include "mmu.h"
#include "block.h"
#include "cap/cap.h"
#include "inbound/syscall.h"

extern void stack_chk_init(void);
extern void exo_entropy_mix(uint64_t sample);

extern uint8_t _bss_start[];
extern uint8_t _bss_end[];

#ifdef EXO_MAILBOX_TEST
enum { MAILBOX_TEST_PING = 1, MAILBOX_TEST_PONG = 2 };
static uint32_t mailbox_test_error;
#define MAILBOX_TEST_TIMEOUT_US 1000000ULL

static void mailbox_test_handler(const struct core_message *message) {
    if (message->source != 0 || message->type != MAILBOX_TEST_PING ||
        core_mailbox_send(0, MAILBOX_TEST_PONG, message->value) != CORE_MESSAGE_SENT) {
        __atomic_store_n(&mailbox_test_error, 1, __ATOMIC_RELEASE);
    }
}

static bool mailbox_test(void) {
    struct core_message message;
    if (core_mailbox_send(EXO_MAX_CPUS, 0, 0) != CORE_MESSAGE_INVALID_CPU ||
        core_mailbox_send(0, MAILBOX_TEST_PING, 42) != CORE_MESSAGE_SENT ||
        core_mailbox_send(0, MAILBOX_TEST_PING, 43) != CORE_MESSAGE_FULL ||
        !core_mailbox_receive(&message) ||
        message.source != 0 || message.type != MAILBOX_TEST_PING || message.value != 42 ||
        core_mailbox_receive(&message)) return false;

    uint32_t count = arch_cpu_count();
    if (count < EXO_MAX_CPUS &&
        core_mailbox_send(count, 0, 0) != CORE_MESSAGE_OFFLINE) return false;

    for (uint32_t cpu = 1; cpu < count; cpu++) {
        if (!arch_cpu_online(cpu)) return false;
        for (uint64_t sequence = 0; sequence < 128; sequence++) {
            if (core_mailbox_send(cpu, MAILBOX_TEST_PING, sequence) != CORE_MESSAGE_SENT) return false;
            bool received = false;
            uint64_t deadline = exo_clock_deadline_us(MAILBOX_TEST_TIMEOUT_US);
            for (;;) {
                bool expired = exo_clock_passed(deadline);
                if (__atomic_load_n(&mailbox_test_error, __ATOMIC_ACQUIRE)) return false;
                if (core_mailbox_receive(&message)) {
                    if (message.source != cpu || message.type != MAILBOX_TEST_PONG ||
                        message.value != sequence) return false;
                    received = true;
                    break;
                }
                if (expired) break;
                arch_cpu_pause();
            }
            if (!received) return false;
        }
    }

    uint32_t expected = 0;
    for (uint32_t cpu = 1; cpu < count; cpu++) {
        if (core_mailbox_send(cpu, MAILBOX_TEST_PING, 0xabc000U + cpu) != CORE_MESSAGE_SENT)
            return false;
        expected |= 1U << cpu;
    }
    uint32_t received = 0;
    uint64_t deadline = exo_clock_deadline_us(MAILBOX_TEST_TIMEOUT_US);
    while (received != expected) {
        bool expired = exo_clock_passed(deadline);
        if (__atomic_load_n(&mailbox_test_error, __ATOMIC_ACQUIRE)) return false;
        if (!core_mailbox_receive(&message)) {
            if (expired) break;
            arch_cpu_pause();
            continue;
        }
        if (message.source == 0 || message.source >= count ||
            message.type != MAILBOX_TEST_PONG || message.value != 0xabc000U + message.source ||
            (received & (1U << message.source))) return false;
        received |= 1U << message.source;
    }
    if (received != expected) return false;
    return true;
}
#endif

static __attribute__((noreturn)) void boot_fatal(const char *reason) {
    kprint(reason);
    arch_halt_forever();
}

__attribute__((section(".text.entry"), no_stack_protector))
void kmain(struct boot_info *info) {

    for (volatile uint8_t *p = _bss_start; p < _bss_end; p++) {
        *p = 0;
    }

    arch_console_init();
    exo_entropy_mix(1);
    stack_chk_init();

    kprint("\n=== Exokernel 64-bit Booted ===\n");

    exo_entropy_mix(2);
    arch_cpu_init();
    exo_entropy_mix(3);

    /* Before the first disk access: every hardware wait is bounded by this clock. */
    if (!arch_clock_init())
        boot_fatal("[CLOCK] FATAL: could not calibrate the kernel clock.\n");
    kprint("[CLOCK] Counter cycles per microsecond: ");
    kprint_hex(arch_clock_cycles_per_us());
    kprint("\n");
#ifdef EXO_CLOCK_TEST
    /* tests/clock_qemu.py times these lines on the host: a fixed delay, then a polled
     * wait for something that never happens, written the way every polled wait is. */
    kprint("[CLOCK TEST] start\n");
    exo_clock_delay_us(EXO_CLOCK_TEST_US);
    kprint("[CLOCK TEST] delayed\n");
    uint64_t clock_test_deadline = exo_clock_deadline_us(EXO_CLOCK_TEST_US);
    for (volatile bool done = false;;) {
        bool expired = exo_clock_passed(clock_test_deadline);
        if (done) break;
        if (expired) {
            kprint("[CLOCK TEST] timed out\n");
            break;
        }
        arch_cpu_pause();
    }
#endif

    pmm_init(info);
    block_candidates_init();
    arch_storage_discover(info);
#ifdef EXO_ALLOW_UNINSPECTABLE_DISK
    kprint("[BLOCK] WARNING: EXO_ALLOW_UNINSPECTABLE_DISK enabled; uninspectable count=");
    kprint_hex(block_uninspectable_count());
    kprint("\n");
#endif
    uint64_t boot_scratch = pmm_alloc_frame();
    if (!boot_scratch) boot_fatal("[BLOCK] Failed to allocate boot scan buffer.\n");
    int boot_status = block_select_boot_device(info, arch_phys_ptr(boot_scratch),
                                                boot_scratch);
    pmm_free_frame(boot_scratch);
    if (boot_status != BLOCK_OK) {
        if (boot_status == BLOCK_ERR_BOOT_ID) kprint("[BLOCK] Invalid boot volume identity.\n");
        else if (boot_status == BLOCK_ERR_NO_MATCH) kprint("[BLOCK] No matching boot disk.\n");
        else if (boot_status == BLOCK_ERR_AMBIGUOUS) kprint("[BLOCK] Ambiguous boot disks.\n");
        else {
            kprint("[BLOCK] Incomplete boot disk discovery or read failure; uninspectable count=");
            kprint_hex(block_uninspectable_count());
            kprint("\n");
        }
        boot_fatal("[BLOCK] FATAL: refusing disk access.\n");
    }
    kprint("[BLOCK] Boot disk selected.\n");
    if (!exo_syscall_io_init()) boot_fatal("[BLOCK] Failed to allocate disk I/O buffer.\n");
#ifdef EXO_BLOCK_TEST
    uint64_t block_test_frame = pmm_alloc_frame();
    bool block_test_ok = block_test_frame &&
        block_sync_io(0, 8, block_test_frame, false) == BLOCK_OK &&
        ((const uint8_t *)arch_phys_ptr(block_test_frame))[510] == 0x55 &&
        ((const uint8_t *)arch_phys_ptr(block_test_frame))[511] == 0xAA &&
        block_sync_io(0, 1, block_test_frame, true) == BLOCK_ERR_IO &&
        block_sync_io(1ULL << 48, 1, block_test_frame, false) == BLOCK_ERR_INVALID &&
        block_submit_async(&(struct block_async_req){
            .lba = 0, .sector_count = 1, .phys_addr = block_test_frame,
        }) == BLOCK_ERR_UNSUPPORTED;
    if (block_test_frame) pmm_free_frame(block_test_frame);
    if (!block_test_ok) boot_fatal("[BLOCK TEST] FAIL\n");
    kprint("[BLOCK TEST] PASS\n");
#endif
    exo_entropy_mix(4 ^ pmm_free_frames());
    uint64_t kstack_phys = pmm_alloc_frame();
    if (!kstack_phys) boot_fatal("[BOOT] FATAL: Could not allocate kernel stack.\n");
    uint64_t kstack_top = (uint64_t)(uintptr_t)arch_phys_ptr(kstack_phys) + PAGE_SIZE;

    arch_traps_init(kstack_top);
    arch_tick_init(EXO_TICK_HZ);
    exo_entropy_mix(5);
    exo_cap_init();

    uint64_t kernel_space = mmu_current_space();
    sched_init(kernel_space);
#ifdef EXO_MAILBOX_TEST
    core_mailbox_init(mailbox_test_handler);
#endif
    arch_smp_init(kstack_top);
#if !defined(EXO_BLOCK_POLL_ONLY) && !defined(EXO_AHCI_MSI_TEST)
    if (!block_enable_irq()) kprint("[BLOCK] IRQ DMA unavailable; using polled I/O.\n");
#endif
    kprint("[BLOCK] Backend: ");
    kprint(block_backend_name());
    kprint("\n");
#ifdef EXO_MAILBOX_TEST
    kprint(mailbox_test() ? "[MAILBOX TEST] PASS\n" : "[MAILBOX TEST] FAIL\n");
#endif

    const char *boot_tasks_error = arch_boot_tasks_start();
    if (boot_tasks_error) boot_fatal(boot_tasks_error);

    exo_entropy_mix(6);
    stack_chk_init();
    sched_start();
}