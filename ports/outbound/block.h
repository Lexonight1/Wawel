#ifndef _PORTS_OUTBOUND_BLOCK_H_
#define _PORTS_OUTBOUND_BLOCK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "exo_config.h"

struct boot_info;

enum block_status {
    BLOCK_OK = 0,
    BLOCK_ERR_INVALID = -1,
    BLOCK_ERR_UNSUPPORTED = -2,
    BLOCK_ERR_IO = -3,
    BLOCK_ERR_INCOMPLETE = -4,
    BLOCK_ERR_NO_MATCH = -5,
    BLOCK_ERR_AMBIGUOUS = -6,
    BLOCK_ERR_BOOT_ID = -7,
    BLOCK_ERR_AGAIN = -8,
};

/* The disk's areas, none over another: the head of the kernel, the filesystem's tables, the
 * rest of the kernel, the shell, the files' bytes. */
_Static_assert(KERNEL_LBA + KERNEL_HEAD_SECTORS <= EXOFS_BASE_LBA &&
               EXOFS_END_LBA + KERNEL_MAX_SECTORS - KERNEL_HEAD_SECTORS <= SHELL_DISK_LBA &&
               SHELL_DISK_LBA + SHELL_DISK_SECTORS <= EXOFS_DATA_LBA, "areas of the disk overlap");

static inline bool block_range_within(uint64_t lba, uint64_t count, uint64_t start, uint64_t end) {
    return lba >= start && lba < end && count <= end - lba;
}

/* What may be written on a disk of this system, by whoever asks: the filesystem's two
 * areas. Every disk's driver refuses the rest, and so do the calls that reach it. */
static inline bool block_write_allowed(uint64_t lba, uint64_t count) {
    return block_range_within(lba, count, EXOFS_BASE_LBA, EXOFS_END_LBA) ||
           block_range_within(lba, count, EXOFS_DATA_LBA, EXOFS_DATA_END_LBA);
}

#define BLOCK_MAX_CANDIDATES 8
#define BLOCK_IRQ_MAX_SEGMENTS 9
/* Requests an IRQ backend must queue before it may return BLOCK_ERR_AGAIN:
 * the whole async request pool plus one blocking request per task. */
#define BLOCK_IRQ_QUEUE_SLOTS 272U

struct block_irq_segment {
    uint64_t phys_addr;
    uint32_t length;
};

struct block_irq_req {
    uint64_t lba;
    uint32_t sector_count;
    bool is_write;
    uint32_t segment_count;
    struct block_irq_segment segments[BLOCK_IRQ_MAX_SEGMENTS];
    bool (*data_done)(void *context);
    void (*complete)(void *context, int status);
    void *context;
};

struct block_async_req {
    uint64_t lba;
    uint32_t sector_count;
    uint64_t phys_addr;
    bool is_write;
    uint32_t caller_tag;
    uint32_t caller_tid;
};

struct block_ops {
    const char *name;
    uint64_t total_sectors; /* Zero means the device capacity is unknown. */
    int (*sync_io)(void *ctx, uint64_t lba, uint32_t count,
                   uint64_t phys_addr, bool is_write);
    int (*submit_async)(void *ctx, const struct block_async_req *req);
    bool (*enable_irq)(void *ctx);
    int (*submit_irq)(void *ctx, struct block_irq_req *req);
    void (*irq_tick)(void *ctx);
    bool (*irq_busy)(void *ctx); /* a request is in flight or queued: irq_tick is needed */
};

/* Register only during single-threaded initialization, before any I/O.
 * The operations table and context must outlive the registered device. */
bool block_register_device(const struct block_ops *ops, void *ctx);

/* These functions are only for single-threaded boot-time discovery. An
 * uninspectable device or controller must be reported as incomplete. */
void block_candidates_init(void);
bool block_candidate_add(const struct block_ops *ops, void *ctx);
void block_candidates_mark_incomplete(void);
void block_report_uninspectable(void);
uint32_t block_uninspectable_count(void);

/* Which disk the kernel was booted from is the architecture's to recognise: the boot path
 * leaves an identity in boot_info, and only the architecture knows what that identity is
 * and where on a disk to look for it. The block layer keeps the rule: the system boots
 * only if exactly one candidate is that disk and none was left uninspected. */

/* A candidate disk as the check may read it. read() fetches one sector into `sector`
 * and is false if the disk could not be read. */
struct boot_disk {
    bool (*read)(const struct boot_disk *disk, uint64_t lba);
    const uint8_t *sector; /* SECTOR_SIZE bytes: the sector last read */
    void *context;         /* the block layer's */
};

enum boot_disk_verdict {
    BOOT_DISK_MATCH,      /* this is the disk the kernel was booted from */
    BOOT_DISK_OTHER,      /* a readable disk that is not */
    BOOT_DISK_UNREADABLE, /* a read failed: it cannot be told */
};

/* Did the boot path hand over an identity to look for at all? */
bool arch_boot_identity_present(const struct boot_info *info);
/* Is `disk` the one this kernel was booted from? */
enum boot_disk_verdict arch_boot_disk_check(const struct boot_info *info,
                                            const struct boot_disk *disk);

/* scratch_virt and scratch_phys refer to the same writable, pinned 512-byte
 * buffer. Failure clears the active device; success binds the sole match. */
int block_select_boot_device(const struct boot_info *info,
                             void *scratch_virt, uint64_t scratch_phys);

/* Buffers must remain pinned and device-accessible until I/O has stopped.
 * The caller must not hold the kernel lock during synchronous I/O. Async
 * requests use one aligned 4 KiB page; their notification authority must
 * also remain valid through completion, including after task exit. Callers
 * must validate notification authority and never trust user-supplied task IDs. */
int block_sync_io(uint64_t lba, uint32_t count, uint64_t phys_addr, bool is_write);
int block_submit_async(const struct block_async_req *req);

/* Boot-time activation follows interrupt-controller initialization. Requests
 * and their backing frames must remain valid until the completion callback. */
bool block_enable_irq(void);
/* Name of the selected backend in its current mode, for the boot log. */
const char *block_backend_name(void);
bool block_irq_enabled(void);
int block_submit_irq(struct block_irq_req *req);
void block_irq_tick(void);
/* True while an interrupt-driven request is in flight or queued, so the tick must run. */
bool block_irq_busy(void);

#ifdef EXO_AHCI_MSI_TEST
bool block_candidate_is_active(const struct block_ops *ops, const void *ctx);
#endif

#endif
