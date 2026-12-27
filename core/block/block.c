#include "block.h"
#include "exo_config.h"
#include "clock.h"

static const struct block_ops *active_ops;
static void *active_ctx;
static bool irq_enabled;

struct block_candidate {
    const struct block_ops *ops;
    void *ctx;
};

static struct block_candidate candidates[BLOCK_MAX_CANDIDATES];
static uint32_t candidate_count;
static bool candidates_incomplete;
static uint32_t uninspectable_devices;

#ifdef EXO_AHCI_MSI_TEST
bool block_candidate_is_active(const struct block_ops *ops, const void *ctx) {
    return active_ops == ops && active_ctx == ctx;
}
#endif

void block_candidates_init(void) {
    active_ops = 0;
    active_ctx = 0;
    irq_enabled = false;
    candidate_count = 0;
    candidates_incomplete = false;
    uninspectable_devices = 0;
}

bool block_candidate_add(const struct block_ops *ops, void *ctx) {
    if (!ops || !ops->name || !ops->sync_io || candidate_count >= BLOCK_MAX_CANDIDATES) {
        candidates_incomplete = true;
        return false;
    }
    candidates[candidate_count++] = (struct block_candidate){ops, ctx};
    return true;
}

void block_candidates_mark_incomplete(void) {
    candidates_incomplete = true;
}

void block_report_uninspectable(void) {
    if (uninspectable_devices != UINT32_MAX) uninspectable_devices++;
}

uint32_t block_uninspectable_count(void) {
    return uninspectable_devices;
}

/* What boot_disk.read() needs to read a sector of one candidate into the scratch buffer. */
struct candidate_source {
    const struct block_candidate *candidate;
    uint64_t scratch_phys;
};

static bool read_candidate_sector(const struct boot_disk *disk, uint64_t lba) {
    const struct candidate_source *source = disk->context;
    return source->candidate->ops->sync_io(source->candidate->ctx, lba, 1,
                                           source->scratch_phys, false) == BLOCK_OK;
}

int block_select_boot_device(const struct boot_info *info,
                             void *scratch_virt, uint64_t scratch_phys) {
    uint32_t matches = 0, selected = 0;

    active_ops = 0;
    active_ctx = 0;
    irq_enabled = false;
    if (!info || !arch_boot_identity_present(info)) return BLOCK_ERR_BOOT_ID;
    if (!scratch_virt || !scratch_phys || scratch_phys > UINT64_MAX - SECTOR_SIZE)
        return BLOCK_ERR_INVALID;
    if (candidates_incomplete) return BLOCK_ERR_INCOMPLETE;
#ifndef EXO_ALLOW_UNINSPECTABLE_DISK
    if (uninspectable_devices) return BLOCK_ERR_INCOMPLETE;
#endif

    for (uint32_t i = 0; i < candidate_count; i++) {
        struct candidate_source source = {&candidates[i], scratch_phys};
        const struct boot_disk disk = {read_candidate_sector, scratch_virt, &source};
        /* A disk too small to hold the filesystem counts as one that could not be read. */
        bool too_small = candidates[i].ops->total_sectors &&
                         candidates[i].ops->total_sectors <= EXOFS_BASE_LBA;
        enum boot_disk_verdict verdict =
            too_small ? BOOT_DISK_UNREADABLE : arch_boot_disk_check(info, &disk);
        if (verdict == BOOT_DISK_UNREADABLE) {
            block_report_uninspectable();
            return BLOCK_ERR_INCOMPLETE;
        }
        if (verdict == BOOT_DISK_MATCH) {
            selected = i;
            matches++;
        }
    }
    if (!matches) return BLOCK_ERR_NO_MATCH;
    if (matches != 1) return BLOCK_ERR_AMBIGUOUS;
    active_ops = candidates[selected].ops;
    active_ctx = candidates[selected].ctx;
    return BLOCK_OK;
}

bool block_register_device(const struct block_ops *ops, void *ctx) {
    if (!ops || !ops->name || !ops->sync_io) return false;
    active_ctx = ctx;
    active_ops = ops;
    irq_enabled = false;
    return true;
}

static bool block_range_valid(uint64_t lba, uint32_t count, uint64_t phys_addr) {
    if (!active_ops || !count || !phys_addr || lba > UINT64_MAX - count ||
        phys_addr > UINT64_MAX - (uint64_t)count * SECTOR_SIZE) return false;
    return !active_ops->total_sectors ||
           (lba < active_ops->total_sectors && count <= active_ops->total_sectors - lba);
}

const char *block_backend_name(void) {
    return active_ops ? active_ops->name : "none";
}

int block_sync_io(uint64_t lba, uint32_t count, uint64_t phys_addr, bool is_write) {
    if (!block_range_valid(lba, count, phys_addr)) return BLOCK_ERR_INVALID;
    return active_ops->sync_io(active_ctx, lba, count, phys_addr, is_write);
}

int block_submit_async(const struct block_async_req *req) {
    if (!req || !block_range_valid(req->lba, req->sector_count, req->phys_addr) ||
        (req->phys_addr & (ARCH_PAGE_SIZE - 1)) ||
        req->sector_count > ARCH_PAGE_SIZE / SECTOR_SIZE) return BLOCK_ERR_INVALID;
    if (!active_ops->submit_async) return BLOCK_ERR_UNSUPPORTED;
    return active_ops->submit_async(active_ctx, req);
}

bool block_enable_irq(void) {
    if (irq_enabled) return true;
    if (!active_ops || !active_ops->enable_irq || !active_ops->submit_irq ||
        !active_ops->irq_tick || !active_ops->irq_busy ||
        !active_ops->enable_irq(active_ctx)) return false;
    irq_enabled = true;
    return true;
}

bool block_irq_enabled(void) {
    return irq_enabled;
}

int block_submit_irq(struct block_irq_req *req) {
    if (!irq_enabled) return BLOCK_ERR_UNSUPPORTED;
    if (!req || !req->complete || !req->segment_count ||
        req->segment_count > BLOCK_IRQ_MAX_SEGMENTS ||
        !block_range_valid(req->lba, req->sector_count, req->segments[0].phys_addr))
        return BLOCK_ERR_INVALID;
    arch_tick_set(true); /* a request in flight is timed by the tick */
    return active_ops->submit_irq(active_ctx, req);
}

void block_irq_tick(void) {
    if (irq_enabled) active_ops->irq_tick(active_ctx);
}

bool block_irq_busy(void) {
    return irq_enabled && active_ops->irq_busy(active_ctx);
}
