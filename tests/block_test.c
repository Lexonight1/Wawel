#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "block.h"
#include "boot_info.h"
#include "exo_config.h"

static int calls;
static int sync_io(void *ctx, uint64_t lba, uint32_t count, uint64_t phys, bool write) {
    assert(ctx == &calls && lba == 92 && count == 8 && phys == 0x1000 && write);
    calls++;
    return BLOCK_ERR_IO;
}

/* An interrupt-driven device, to check that the tick runs while a request is in flight. */
static bool tick_on, irq_busy_now, tick_was_on_at_submit;
static unsigned irq_submits;
void arch_tick_set(bool enabled) { tick_on = enabled; }
static bool irq_enable(void *ctx) { (void)ctx; return true; }
static int irq_submit(void *ctx, struct block_irq_req *req) {
    (void)ctx; (void)req;
    tick_was_on_at_submit = tick_on;
    irq_submits++;
    return BLOCK_OK;
}
static void irq_tick(void *ctx) { (void)ctx; }
static bool irq_busy(void *ctx) { (void)ctx; return irq_busy_now; }
static void irq_complete(void *context, int status) { (void)context; (void)status; }

static void test_irq_tick_control(void) {
    struct block_ops irq = {.name = "test-irq", .total_sectors = 100, .sync_io = sync_io,
                            .enable_irq = irq_enable, .submit_irq = irq_submit,
                            .irq_tick = irq_tick};
    assert(block_register_device(&irq, &calls));
    assert(!block_irq_busy());                 /* not interrupt-driven yet */
    assert(!block_enable_irq());               /* a backend must say when it is busy */
    irq.irq_busy = irq_busy;
    assert(block_enable_irq());
    irq_busy_now = true;
    assert(block_irq_busy());
    irq_busy_now = false;
    assert(!block_irq_busy());

    /* Submitting resumes the tick before the backend sees the request. */
    struct block_irq_req request = {
        .lba = 10, .sector_count = 1, .segment_count = 1,
        .segments = {{0x1000, 512}}, .complete = irq_complete,
    };
    tick_on = false;
    assert(block_submit_irq(&request) == BLOCK_OK && irq_submits == 1);
    assert(tick_on && tick_was_on_at_submit);
    /* A request that is refused does not reach the backend. */
    request.complete = 0;
    assert(block_submit_irq(&request) == BLOCK_ERR_INVALID && irq_submits == 1);
}

static int submit_async(void *ctx, const struct block_async_req *req) {
    assert(ctx == &calls && req->lba == 92 && req->sector_count == 8 &&
           req->phys_addr == 0x1000 && req->caller_tag == 27);
    calls++;
    return BLOCK_OK;
}

struct fake_disk {
    uint8_t stage2[512];
    uint8_t superblock[512];
    uint64_t fail_lba;
    unsigned reads;
};

static int fake_disk_io(void *ctx, uint64_t lba, uint32_t count, uint64_t phys, bool write) {
    struct fake_disk *disk = ctx;
    assert(count == 1 && !write);
    disk->reads++;
    if (lba == disk->fail_lba) return BLOCK_ERR_IO;
    assert(lba == STAGE2_LBA || lba == EXOFS_BASE_LBA);
    memcpy((void *)(uintptr_t)phys, lba == STAGE2_LBA ? disk->stage2 : disk->superblock, 512);
    return BLOCK_OK;
}

static void test_boot_selection(void) {
    const struct block_ops ops = {.name = "candidate", .total_sectors = 1000,
                                  .sync_io = fake_disk_io};
    struct boot_info info = {.magic = BOOT_MAGIC};
    struct fake_disk disk = {.fail_lba = UINT64_MAX};
    struct fake_disk other;
    uint8_t scratch[512];
    uint64_t phys = (uint64_t)(uintptr_t)scratch;
    memcpy(disk.stage2, "\xeb\x18" "EXK2", 6);
    for (unsigned i = 0; i < 16; i++) {
        info.boot_volume_id[i] = (uint8_t)(i + 1);
        info.boot_fs_header[i] = (uint8_t)(i + 17);
    }
    memcpy(disk.stage2 + 10, info.boot_volume_id, 16);
    memcpy(disk.superblock, info.boot_fs_header, 16);
    other = disk;
    other.stage2[10] ^= 1;

    block_candidates_init();
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_NO_MATCH);
    assert(block_candidate_add(&ops, &other));
    assert(block_candidate_add(&ops, &disk));
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_OK);
    assert(other.reads == 2 && disk.reads == 2);
    assert(block_sync_io(STAGE2_LBA, 1, phys, false) == BLOCK_OK);
    assert(memcmp(scratch + 10, info.boot_volume_id, 16) == 0);

    other = disk;
    block_candidates_init();
    assert(block_candidate_add(&ops, &disk));
    assert(block_candidate_add(&ops, &other));
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_AMBIGUOUS);
    assert(block_sync_io(STAGE2_LBA, 1, phys, false) == BLOCK_ERR_INVALID);

    other.stage2[10] ^= 1;
    other.fail_lba = EXOFS_BASE_LBA;
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_INCOMPLETE);
    assert(block_uninspectable_count() == 1);
    other.fail_lba = UINT64_MAX;
    block_candidates_init();
    assert(block_candidate_add(&ops, &disk));
    assert(block_candidate_add(&ops, &other));
    disk.superblock[0] ^= 1;
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_NO_MATCH);
    disk.superblock[0] ^= 1;
    block_report_uninspectable();
    assert(block_uninspectable_count() == 1);
#ifdef EXO_ALLOW_UNINSPECTABLE_DISK
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_OK);
#else
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_INCOMPLETE);
#endif
    block_candidates_mark_incomplete();
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_INCOMPLETE);

    block_candidates_init();
    assert(block_uninspectable_count() == 0);
    for (unsigned i = 0; i < BLOCK_MAX_CANDIDATES; i++)
        assert(block_candidate_add(&ops, &disk));
    assert(!block_candidate_add(&ops, &disk));
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_INCOMPLETE);
    block_candidates_init();
    assert(!block_candidate_add(0, 0));
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_INCOMPLETE);

    block_candidates_init();
    assert(block_candidate_add(&ops, &disk));
    info.magic = 0x534F5845;
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_BOOT_ID);
    info.magic = BOOT_MAGIC;
    memset(info.boot_volume_id, 0, sizeof(info.boot_volume_id));
    assert(block_select_boot_device(&info, scratch, phys) == BLOCK_ERR_BOOT_ID);
    assert(block_sync_io(STAGE2_LBA, 1, phys, false) == BLOCK_ERR_INVALID);
}

int main(void) {
    const struct block_ops pio = {.name = "test-pio", .total_sectors = 100,
                                  .sync_io = sync_io};
    const struct block_ops async = {.name = "test-async", .total_sectors = 100,
                                    .sync_io = sync_io, .submit_async = submit_async};
    struct block_async_req req = {
        .lba = 92, .sector_count = 8, .phys_addr = 0x1000, .caller_tag = 27,
    };

    assert(block_sync_io(92, 8, 0x1000, true) == BLOCK_ERR_INVALID);
    assert(!block_register_device(0, 0));
    assert(!block_register_device(&(struct block_ops){0}, 0));
    assert(block_register_device(&pio, &calls));
    assert(block_sync_io(92, 8, 0x1000, true) == BLOCK_ERR_IO && calls == 1);
    assert(block_sync_io(93, 8, 0x1000, true) == BLOCK_ERR_INVALID);
    assert(block_sync_io(UINT64_MAX, 1, 0x1000, true) == BLOCK_ERR_INVALID);
    assert(block_sync_io(0, 1, UINT64_MAX - 100, true) == BLOCK_ERR_INVALID);
    assert(block_sync_io(92, 0, 0x1000, true) == BLOCK_ERR_INVALID);
    assert(block_sync_io(92, 8, 0, true) == BLOCK_ERR_INVALID);
    assert(block_submit_async(&req) == BLOCK_ERR_UNSUPPORTED);
    assert(!block_register_device(&(struct block_ops){0}, 0));
    assert(block_submit_async(&req) == BLOCK_ERR_UNSUPPORTED);
    assert(block_register_device(&async, &calls));
    assert(block_submit_async(&req) == BLOCK_OK && calls == 2);
    req.phys_addr++;
    assert(block_submit_async(&req) == BLOCK_ERR_INVALID);
    req.phys_addr = 0x1000;
    req.sector_count = 9;
    assert(block_submit_async(&req) == BLOCK_ERR_INVALID);
    req.phys_addr = UINT64_MAX - 4095;
    req.sector_count = 8;
    assert(block_submit_async(&req) == BLOCK_ERR_INVALID);
    assert(block_submit_async(0) == BLOCK_ERR_INVALID);
    test_irq_tick_control();
    test_boot_selection();
    return 0;
}
