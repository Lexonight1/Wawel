#include "ahci_dma.h"
#include "block.h"
#include "console.h"
#include "exo_config.h"
#include "mm/pmm.h"
#include "mmu.h"
#include "pci.h"
#include "smp.h"
#include "lapic.h"
#include "clock.h"

#define AHCI_DMA_VADDR 0xFFFF800001000000ULL
#define AHCI_CONTROLLER_STRIDE 0x4000ULL
#define AHCI_MAX_CONTROLLERS 8U
/* Polled waits are bounded by the kernel clock. Host tests shorten them. */
#ifndef AHCI_STOP_TIMEOUT_US
/* Command engine and FIS receive stop. Linux libahci waits 500 ms for the engine ("this
 * could be as long as 500 msec") and 1000 ms for FIS receive ("spec says 500ms, give it
 * 1000"). */
#define AHCI_STOP_TIMEOUT_US 1000000ULL
#endif
#ifndef AHCI_HANDOFF_TIMEOUT_US
#define AHCI_HANDOFF_TIMEOUT_US 2000000ULL /* firmware releasing the controller */
#endif
#ifndef AHCI_COMMAND_TIMEOUT_US
/* One polled command: the 30 s the interrupt-driven path allows (AHCI_TIMEOUT_TICKS). */
#define AHCI_COMMAND_TIMEOUT_US 30000000ULL
#endif
#define AHCI_PORT_BASE 0x100U
#define AHCI_PORT_STRIDE 0x80U
#define AHCI_ERROR_BITS ((1U << 30) | (1U << 29) | (1U << 28) | \
                         (1U << 27) | (1U << 26) | (1U << 24))
#define AHCI_FIFO_SIZE BLOCK_IRQ_QUEUE_SLOTS
#define AHCI_TIMEOUT_TICKS 3000U

struct ahci_command_header {
    uint16_t flags;
    uint16_t prdtl;
    uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t reserved[4];
};

#define AHCI_MAX_SLOTS 32U
#define AHCI_TABLES_PER_FRAME 16U
#define AHCI_MAX_PRDT 8U

struct ahci_prdt_entry {
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t dbc;
};

/* 256 bytes keeps every table 128-byte aligned, as CTBA requires, and packs
 * the 32 slots into two frames. */
struct ahci_command_table {
    uint8_t cfis[64];
    uint8_t acmd[16];
    uint8_t reserved[48];
    struct ahci_prdt_entry prdt[AHCI_MAX_PRDT];
};

_Static_assert(sizeof(struct ahci_command_header) == 32, "AHCI command header size");
_Static_assert(sizeof(struct ahci_command_table) == 256, "AHCI command table size");
_Static_assert(AHCI_TABLES_PER_FRAME * sizeof(struct ahci_command_table) == PAGE_SIZE,
               "AHCI command tables must fill a frame");

struct ahci_ncq_slot {
    struct block_irq_req *req;
    uint32_t ticks;
};

struct ahci_port_ctx {
    volatile uint32_t *port;
    volatile uint32_t *hba;
    volatile struct ahci_command_header *header;
    struct ahci_command_table *tables[AHCI_MAX_SLOTS / AHCI_TABLES_PER_FRAME];
    uint64_t bounce_phys;
    uint64_t sectors;
    uint32_t ncq_max_depth;
    uint16_t bdf;
    uint8_t port_number;
    exo_spinlock_t lock;
    bool poisoned;
    bool command_engine_stopped;
    bool irq_active;
    bool irq_reported;
    struct block_irq_req *pending[AHCI_FIFO_SIZE];
    uint32_t pending_head;
    uint32_t pending_count;
    struct block_irq_req *active;
    uint32_t offset;
    uint32_t issued_bytes;
    uint32_t ticks;
    bool issued_bounce;
    bool flushing;
    uint32_t ncq_valid_mask;  /* Usable NCQ tags; zero keeps the port single-slot. */
    uint32_t ncq_active_mask; /* Tags issued and not yet reaped. */
    struct ahci_ncq_slot ncq_slots[AHCI_MAX_SLOTS];
};

static struct ahci_port_ctx ahci_ports[BLOCK_MAX_CANDIDATES];
static unsigned port_count;
static unsigned controller_count;
static struct ahci_port_ctx *irq_port;

static void zero_frame(uint64_t phys) {
    uint64_t *frame = (uint64_t *)(uintptr_t)phys;
    for (unsigned i = 0; i < PAGE_SIZE / sizeof(*frame); i++) frame[i] = 0;
}

static bool wait_clear(volatile uint32_t *reg, uint32_t mask, uint64_t timeout_us) {
    uint64_t deadline = exo_clock_deadline_us(timeout_us);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (!(*reg & mask)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

static bool stop_port(volatile uint32_t *port) {
    port[0x18 / 4] &= ~1U;
    if (!wait_clear(&port[0x18 / 4], 1U << 15, AHCI_STOP_TIMEOUT_US)) return false;
    port[0x18 / 4] &= ~(1U << 4);
    if (!wait_clear(&port[0x18 / 4], 1U << 14, AHCI_STOP_TIMEOUT_US)) return false;
    return port[0x34 / 4] == 0 && port[0x38 / 4] == 0;
}

static void quarantine_port(struct ahci_port_ctx *ctx) {
    volatile uint32_t *port = ctx->port;
    ctx->poisoned = true;
    port[0x14 / 4] = 0;
    port[0x18 / 4] &= ~1U;
    ctx->command_engine_stopped = wait_clear(&port[0x18 / 4], 1U << 15, AHCI_STOP_TIMEOUT_US);
    if (!ctx->command_engine_stopped) {
        kprint("[AHCI] Command engine did not stop; DMA frames retained.\n");
        return;
    }
#ifdef EXO_AHCI_UNIT_TEST
    extern void ahci_test_clear_errors(volatile uint32_t *);
    ahci_test_clear_errors(port);
#else
    port[0x30 / 4] = UINT32_MAX;
    port[0x10 / 4] = UINT32_MAX;
#endif
    kprint("[AHCI] Command engine stopped; DMA frames retained.\n");
}

static struct ahci_command_table *ahci_clear_table(const struct ahci_port_ctx *ctx,
                                                   uint32_t slot) {
    struct ahci_command_table *table =
        &ctx->tables[slot / AHCI_TABLES_PER_FRAME][slot % AHCI_TABLES_PER_FRAME];
    uint8_t *raw = (uint8_t *)table;
    for (unsigned i = 0; i < sizeof(*table); i++) raw[i] = 0;
    return table;
}

/* Register host-to-device FIS with a 48-bit LBA; callers add count or tag. */
static void ahci_fis_h2d(uint8_t *cfis, uint8_t command, uint64_t lba) {
    cfis[0] = 0x27;
    cfis[1] = 0x80;
    cfis[2] = command;
    cfis[4] = (uint8_t)lba;
    cfis[5] = (uint8_t)(lba >> 8);
    cfis[6] = (uint8_t)(lba >> 16);
    cfis[7] = 1U << 6;
    cfis[8] = (uint8_t)(lba >> 24);
    cfis[9] = (uint8_t)(lba >> 32);
    cfis[10] = (uint8_t)(lba >> 40);
}

static bool ahci_start_command(struct ahci_port_ctx *ctx, uint8_t command, uint64_t lba,
                               uint16_t count, uint32_t bytes, uint64_t data_phys,
                               bool write) {
    volatile uint32_t *port = ctx->port;
    if (ctx->poisoned) return false;
    if (bytes && (!data_phys || (data_phys & 1U) || (bytes & 1U) ||
                  data_phys >= PMM_MAX_PHYS || bytes > PMM_MAX_PHYS - data_phys ||
                  bytes > PAGE_SIZE - (data_phys & (PAGE_SIZE - 1)))) return false;
    if (port[0x38 / 4] || port[0x34 / 4] || (port[0x20 / 4] & 0x88U)) {
        quarantine_port(ctx);
        kprint("[AHCI] Port busy; quarantined.\n");
        return false;
    }

    struct ahci_command_table *table = ahci_clear_table(ctx, 0);
    ctx->header->flags = 5U | (write ? 1U << 6 : 0U);
    ctx->header->prdtl = bytes ? 1 : 0;
    ctx->header->prdbc = 0;
    if (bytes) {
        table->prdt[0] = (struct ahci_prdt_entry){
            .dba = (uint32_t)data_phys, .dbau = (uint32_t)(data_phys >> 32), .dbc = bytes - 1,
        };
    }
    ahci_fis_h2d(table->cfis, command, lba);
    table->cfis[12] = (uint8_t)count;
    table->cfis[13] = (uint8_t)(count >> 8);
#ifdef EXO_AHCI_UNIT_TEST
    extern void ahci_test_clear_errors(volatile uint32_t *);
    ahci_test_clear_errors(port);
#else
    port[0x10 / 4] = UINT32_MAX;
    port[0x30 / 4] = UINT32_MAX;
#endif
    __atomic_thread_fence(__ATOMIC_RELEASE);
    port[0x38 / 4] = 1U;
    return true;
}

static bool ahci_issue(struct ahci_port_ctx *ctx, uint8_t command, uint64_t lba,
                       uint16_t count, uint32_t bytes, bool write) {
    if (!ahci_start_command(ctx, command, lba, count, bytes, ctx->bounce_phys, write))
        return false;
    volatile uint32_t *port = ctx->port;
    uint64_t deadline = exo_clock_deadline_us(AHCI_COMMAND_TIMEOUT_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        uint32_t status = port[0x10 / 4];
        uint32_t ci = port[0x38 / 4];
        if ((status & AHCI_ERROR_BITS) || port[0x30 / 4] ||
            (port[0x20 / 4] & 0x21U)) break;
        if (!(ci & 1U)) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (!(port[0x10 / 4] & AHCI_ERROR_BITS) &&
                !port[0x30 / 4] &&
                !(port[0x20 / 4] & 0x21U) &&
                (!bytes || ctx->header->prdbc == bytes)) return true;
            break;
        }
        if (expired) break;
        arch_cpu_pause();
    }
    /* A failed command may still DMA. Never reuse or free its private frames. */
    quarantine_port(ctx);
    kprint("[AHCI] Command failed or timed out; port quarantined.\n");
    return false;
}

static int ahci_sync_io(void *opaque, uint64_t lba, uint32_t count,
                        uint64_t phys, bool write) {
    struct ahci_port_ctx *ctx = opaque;
    if (!ctx || !count || count > DISK_MAX_SECTORS_PER_IO || !phys ||
        phys >= PMM_MAX_PHYS || (uint64_t)count * SECTOR_SIZE > PMM_MAX_PHYS - phys ||
        lba >= ctx->sectors || count > ctx->sectors - lba ||
        lba >= (1ULL << 48) || count > (1ULL << 48) - lba)
        return BLOCK_ERR_INVALID;
    if (write && (lba < EXOFS_BASE_LBA || lba >= EXOFS_END_LBA ||
                  count > EXOFS_END_LBA - lba)) return BLOCK_ERR_IO;
    if (ctx->irq_active) return BLOCK_ERR_UNSUPPORTED;

    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    if (ctx->poisoned) {
        exo_spin_unlock_irqrestore(&ctx->lock, flags);
        return BLOCK_ERR_IO;
    }
    uint8_t *buffer = (uint8_t *)(uintptr_t)phys;
    uint8_t *bounce = (uint8_t *)(uintptr_t)ctx->bounce_phys;
    bool ok = true;
    uint32_t remaining = count;
    while (remaining && ok) {
        uint32_t chunk = remaining > 8 ? 8 : remaining;
        uint32_t bytes = chunk * SECTOR_SIZE;
        if (write)
            for (uint32_t i = 0; i < bytes; i++) bounce[i] = buffer[i];
        ok = ahci_issue(ctx, write ? 0x35 : 0x25, lba, (uint16_t)chunk, bytes, write);
        if (ok && !write)
            for (uint32_t i = 0; i < bytes; i++) buffer[i] = bounce[i];
        buffer += bytes;
        lba += chunk;
        remaining -= chunk;
    }
    if (ok && write) ok = ahci_issue(ctx, 0xEA, 0, 0, 0, false);
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
    return ok ? BLOCK_OK : BLOCK_ERR_IO;
}

static void ahci_copy_segments(const struct block_irq_req *req, uint32_t offset,
                               uint8_t *buffer, uint32_t bytes, bool to_segments) {
    for (uint32_t i = 0; i < req->segment_count && bytes; i++) {
        const struct block_irq_segment *segment = &req->segments[i];
        if (offset >= segment->length) {
            offset -= segment->length;
            continue;
        }
        uint32_t chunk = segment->length - offset;
        if (chunk > bytes) chunk = bytes;
        uint8_t *phys = (uint8_t *)(uintptr_t)(segment->phys_addr + offset);
        for (uint32_t n = 0; n < chunk; n++) {
            if (to_segments) phys[n] = buffer[n];
            else buffer[n] = phys[n];
        }
        buffer += chunk;
        bytes -= chunk;
        offset = 0;
    }
}

static bool ahci_issue_irq_data(struct ahci_port_ctx *ctx) {
    struct block_irq_req *req = ctx->active;
    uint32_t total = req->sector_count * SECTOR_SIZE;
    uint32_t offset = ctx->offset;
    uint32_t bytes = total - offset;
    uint64_t phys = 0;
    ctx->issued_bounce = true;
    for (uint32_t i = 0; i < req->segment_count; i++) {
        if (offset >= req->segments[i].length) {
            offset -= req->segments[i].length;
            continue;
        }
        uint32_t available = req->segments[i].length - offset;
        phys = req->segments[i].phys_addr + offset;
        if (!(phys & 1U) && available >= SECTOR_SIZE) {
            if (bytes > available) bytes = available;
            bytes -= bytes % SECTOR_SIZE;
            ctx->issued_bounce = false;
        }
        break;
    }
    if (ctx->issued_bounce) {
        if (bytes > PAGE_SIZE) bytes = PAGE_SIZE;
        phys = ctx->bounce_phys;
        if (req->is_write)
            ahci_copy_segments(req, ctx->offset, (uint8_t *)(uintptr_t)phys, bytes, false);
    }
    ctx->issued_bytes = bytes;
    ctx->ticks = 0;
    return ahci_start_command(ctx, req->is_write ? 0x35 : 0x25,
                              req->lba + ctx->offset / SECTOR_SIZE,
                              (uint16_t)(bytes / SECTOR_SIZE), bytes, phys, req->is_write);
}

static void ahci_finish_irq(struct ahci_port_ctx *ctx, int status) {
    struct block_irq_req *req = ctx->active;
    ctx->active = 0;
    ctx->flushing = false;
    req->complete(req->context, status);
}

static struct block_irq_req *ahci_pop_pending(struct ahci_port_ctx *ctx) {
    struct block_irq_req *req = ctx->pending[ctx->pending_head];
    ctx->pending_head = (ctx->pending_head + 1U) % AHCI_FIFO_SIZE;
    ctx->pending_count--;
    return req;
}

static void ahci_fail_pending(struct ahci_port_ctx *ctx) {
    while (ctx->pending_count) {
        struct block_irq_req *req = ahci_pop_pending(ctx);
        req->complete(req->context, BLOCK_ERR_IO);
    }
}

/* A queued read maps each segment to one PRDT entry: word-aligned and a whole
 * number of sectors. Anything else needs the bounce frame. Writes stay
 * single-slot: they end with FLUSH CACHE EXT, which is not a queued command,
 * and the drive does not advertise FUA. */
static bool ahci_can_ncq_read(const struct ahci_port_ctx *ctx, const struct block_irq_req *req) {
    if (!ctx->ncq_valid_mask || req->is_write || req->segment_count > AHCI_MAX_PRDT) return false;
    for (uint32_t i = 0; i < req->segment_count; i++)
        if ((req->segments[i].phys_addr & 1U) || req->segments[i].length % SECTOR_SIZE)
            return false;
    return true;
}

static struct block_irq_req *ahci_take_ncq(struct ahci_port_ctx *ctx, uint32_t slot) {
    struct block_irq_req *req = ctx->ncq_slots[slot].req;
    ctx->ncq_slots[slot].req = 0;
    ctx->ncq_active_mask &= ~(1U << slot);
    return req;
}

/* READ FPDMA QUEUED in the lowest free tag. The caller checked a tag is free. */
static void ahci_issue_ncq_read(struct ahci_port_ctx *ctx, struct block_irq_req *req) {
    uint32_t slot = (uint32_t)__builtin_ctz(ctx->ncq_valid_mask & ~ctx->ncq_active_mask);
    struct ahci_command_table *table = ahci_clear_table(ctx, slot);
    volatile struct ahci_command_header *header = &ctx->header[slot];
    header->flags = 5U;
    header->prdtl = (uint16_t)req->segment_count;
    header->prdbc = 0;
    for (uint32_t i = 0; i < req->segment_count; i++) {
        table->prdt[i] = (struct ahci_prdt_entry){
            .dba = (uint32_t)req->segments[i].phys_addr,
            .dbau = (uint32_t)(req->segments[i].phys_addr >> 32),
            .dbc = req->segments[i].length - 1,
        };
    }
    ahci_fis_h2d(table->cfis, 0x60, req->lba);
    table->cfis[3] = (uint8_t)req->sector_count;
    table->cfis[11] = (uint8_t)(req->sector_count >> 8);
    table->cfis[12] = (uint8_t)(slot << 3);
    ctx->ncq_slots[slot] = (struct ahci_ncq_slot){.req = req};
    ctx->ncq_active_mask |= 1U << slot;
    __atomic_thread_fence(__ATOMIC_RELEASE);
#ifdef EXO_AHCI_UNIT_TEST
    extern void ahci_test_issue_ncq(volatile uint32_t *, uint32_t);
    ahci_test_issue_ncq(ctx->port, 1U << slot);
#else
    ctx->port[0x34 / 4] = 1U << slot; /* PxSACT before PxCI; both are write-1-to-set. */
    ctx->port[0x38 / 4] = 1U << slot;
#endif
}

/* Queued and non-queued commands must never be outstanding together, so a
 * non-queued request waits for the queue to drain and holds back what follows. */
static bool ahci_can_start(const struct ahci_port_ctx *ctx, const struct block_irq_req *req) {
    if (ctx->active) return false;
    return ahci_can_ncq_read(ctx, req) ? (ctx->ncq_valid_mask & ~ctx->ncq_active_mask) != 0
                                       : !ctx->ncq_active_mask;
}

/* On failure the port holds no reference to the request; the caller reports it. */
static bool ahci_start_request(struct ahci_port_ctx *ctx, struct block_irq_req *req) {
    if (ahci_can_ncq_read(ctx, req)) {
        ahci_issue_ncq_read(ctx, req);
        return true;
    }
    ctx->active = req;
    ctx->offset = 0;
    ctx->flushing = false;
    if (ahci_issue_irq_data(ctx)) return true;
    ctx->active = 0;
    return false;
}

static void ahci_kick_irq(struct ahci_port_ctx *ctx) {
    while (ctx->pending_count && !ctx->poisoned &&
           ahci_can_start(ctx, ctx->pending[ctx->pending_head])) {
        struct block_irq_req *req = ahci_pop_pending(ctx);
        if (!ahci_start_request(ctx, req)) req->complete(req->context, BLOCK_ERR_IO);
    }
    if (ctx->poisoned) ahci_fail_pending(ctx);
}

static struct block_ops ahci_ops;

static bool ahci_enable_irq(void *opaque) {
    struct ahci_port_ctx *ctx = opaque;
    uint8_t apic_id, capability;
    if (!ctx || ctx->poisoned || irq_port || !lapic_bsp_id(&apic_id) ||
        !pci_find_capability(ctx->bdf, 5, &capability) ||
        !pci_enable_msi(ctx->bdf, capability, apic_id, AHCI_IRQ_VECTOR)) return false;
    ctx->port[0x10 / 4] = UINT32_MAX;
    ctx->hba[0x08 / 4] = 1U << ctx->port_number;
    irq_port = ctx;
    ctx->irq_active = true;
#ifndef EXO_AHCI_NO_NCQ
    if (ctx->ncq_max_depth > 1)
        ctx->ncq_valid_mask = ctx->ncq_max_depth >= AHCI_MAX_SLOTS ? UINT32_MAX
                                                         : (1U << ctx->ncq_max_depth) - 1U;
#endif
    ahci_ops.name = ctx->ncq_valid_mask ? "ahci-ncq" : "ahci-irq";
    /* D2H register FIS, Set Device Bits FIS (queued completions) and errors. */
    ctx->port[0x14 / 4] = (1U << 0) | (1U << 3) | AHCI_ERROR_BITS;
    ctx->hba[0x04 / 4] |= 1U << 1;
    kprint("[AHCI] Interrupt-driven DMA enabled.\n");
    return true;
}

static int ahci_submit_irq(void *opaque, struct block_irq_req *req) {
    struct ahci_port_ctx *ctx = opaque;
    if (!ctx || !req || !req->complete || !req->sector_count ||
        req->sector_count > DISK_MAX_SECTORS_PER_IO ||
        !req->segment_count || req->segment_count > BLOCK_IRQ_MAX_SEGMENTS ||
        req->lba >= ctx->sectors || req->sector_count > ctx->sectors - req->lba ||
        req->lba >= (1ULL << 48) || req->sector_count > (1ULL << 48) - req->lba)
        return BLOCK_ERR_INVALID;
    if (req->is_write && (req->lba < EXOFS_BASE_LBA || req->lba >= EXOFS_END_LBA ||
                          req->sector_count > EXOFS_END_LBA - req->lba))
        return BLOCK_ERR_IO;
    uint32_t total = 0;
    for (uint32_t i = 0; i < req->segment_count; i++) {
        uint64_t phys = req->segments[i].phys_addr;
        uint32_t length = req->segments[i].length;
        if (!phys || !length || phys >= PMM_MAX_PHYS || length > PMM_MAX_PHYS - phys ||
            length > PAGE_SIZE - (phys & (PAGE_SIZE - 1)) ||
            length > req->sector_count * SECTOR_SIZE - total) return BLOCK_ERR_INVALID;
        total += length;
    }
    if (total != req->sector_count * SECTOR_SIZE) return BLOCK_ERR_INVALID;

    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    int status = BLOCK_OK;
    if (!ctx->irq_active) status = BLOCK_ERR_UNSUPPORTED;
    else if (ctx->poisoned) status = BLOCK_ERR_IO;
    else if (!ctx->pending_count && ahci_can_start(ctx, req)) {
        /* Never complete from here: the caller is still inside its syscall. */
        if (!ahci_start_request(ctx, req)) status = BLOCK_ERR_IO;
    } else if (ctx->pending_count == AHCI_FIFO_SIZE) status = BLOCK_ERR_AGAIN;
    else {
        uint32_t tail = (ctx->pending_head + ctx->pending_count) % AHCI_FIFO_SIZE;
        ctx->pending[tail] = req;
        ctx->pending_count++;
    }
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
    return status;
}

static bool ahci_port_error(const struct ahci_port_ctx *ctx, uint32_t status) {
    return (status & AHCI_ERROR_BITS) || ctx->port[0x30 / 4] || (ctx->port[0x20 / 4] & 0x21U);
}

static uint32_t ahci_ack_irq(struct ahci_port_ctx *ctx) {
    uint32_t status = ctx->port[0x10 / 4];
    ctx->port[0x10 / 4] = status;
    ctx->hba[0x08 / 4] = 1U << ctx->port_number;
    return status;
}

/* Only once the command engine has stopped can the device no longer touch
 * the frames of outstanding requests. */
static void ahci_fail_outstanding(struct ahci_port_ctx *ctx) {
    if (ctx->active) ahci_finish_irq(ctx, BLOCK_ERR_IO);
    while (ctx->ncq_active_mask) {
        struct block_irq_req *req = ahci_take_ncq(ctx, (uint32_t)__builtin_ctz(ctx->ncq_active_mask));
        req->complete(req->context, BLOCK_ERR_IO);
    }
}

static void ahci_irq_failure(struct ahci_port_ctx *ctx) {
    quarantine_port(ctx);
    kprint("[AHCI] Command failed or timed out; port quarantined.\n");
    if (ctx->command_engine_stopped) ahci_fail_outstanding(ctx);
    ahci_fail_pending(ctx);
}

static void ahci_report_irq_once(struct ahci_port_ctx *ctx) {
    if (ctx->irq_reported) return;
    ctx->irq_reported = true;
    kprint("[AHCI] IRQ completion observed.\n");
}

/* The single non-queued command in slot 0 has finished. */
static void ahci_single_slot_irq(struct ahci_port_ctx *ctx) {
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (ahci_port_error(ctx, ahci_ack_irq(ctx)) ||
        (!ctx->flushing && ctx->header->prdbc != ctx->issued_bytes)) {
        ahci_irq_failure(ctx);
        return;
    }
    ahci_report_irq_once(ctx);
    if (ctx->flushing) {
        ahci_finish_irq(ctx, BLOCK_OK);
        ahci_kick_irq(ctx);
        return;
    }
    struct block_irq_req *req = ctx->active;
    if (ctx->issued_bounce && !req->is_write)
        ahci_copy_segments(req, ctx->offset, (uint8_t *)(uintptr_t)ctx->bounce_phys,
                           ctx->issued_bytes, true);
    ctx->offset += ctx->issued_bytes;
    if (ctx->offset < req->sector_count * SECTOR_SIZE) {
        if (!ahci_issue_irq_data(ctx)) ahci_irq_failure(ctx);
    } else if (req->is_write) {
        if (req->data_done && !req->data_done(req->context)) {
            ahci_irq_failure(ctx);
        } else {
            ctx->flushing = true;
            ctx->ticks = 0;
            if (!ahci_start_command(ctx, 0xEA, 0, 0, 0, 0, false)) ahci_irq_failure(ctx);
        }
    } else {
        ahci_finish_irq(ctx, BLOCK_OK);
        ahci_kick_irq(ctx);
    }
}

/* A tag is done when the device cleared it in both PxSACT and PxCI. PRDBC is
 * not checked: it is not defined for queued commands. */
static void ahci_reap_ncq(struct ahci_port_ctx *ctx) {
    uint32_t done = ctx->ncq_active_mask & ~(ctx->port[0x34 / 4] | ctx->port[0x38 / 4]);
    if (!done) return;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (ahci_port_error(ctx, ctx->port[0x10 / 4])) {
        ahci_irq_failure(ctx);
        return;
    }
    ahci_report_irq_once(ctx);
    while (done) {
        uint32_t slot = (uint32_t)__builtin_ctz(done);
        done &= done - 1;
        struct block_irq_req *req = ahci_take_ncq(ctx, slot);
        req->complete(req->context, BLOCK_OK);
    }
    ahci_kick_irq(ctx);
}

void ahci_irq_handler(void) {
    struct ahci_port_ctx *ctx = irq_port;
    if (!ctx) return;
    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    uint32_t status = ahci_ack_irq(ctx);
    if ((ctx->active || ctx->ncq_active_mask) && ahci_port_error(ctx, status)) ahci_irq_failure(ctx);
    else if (ctx->ncq_active_mask) ahci_reap_ncq(ctx);
    else if (ctx->active && !(ctx->port[0x38 / 4] & 1U)) ahci_single_slot_irq(ctx);
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
}

static bool ahci_timed_out(struct ahci_port_ctx *ctx) {
    if (ctx->active && ++ctx->ticks >= AHCI_TIMEOUT_TICKS) return true;
    for (uint32_t tags = ctx->ncq_active_mask; tags; tags &= tags - 1)
        if (++ctx->ncq_slots[__builtin_ctz(tags)].ticks >= AHCI_TIMEOUT_TICKS) return true;
    return false;
}

static void ahci_irq_tick(void *opaque) {
    struct ahci_port_ctx *ctx = opaque;
    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    if ((ctx->active || ctx->ncq_active_mask) && ctx->poisoned) {
        if (!(ctx->port[0x18 / 4] & (1U << 15))) {
            ctx->command_engine_stopped = true;
            ahci_fail_outstanding(ctx);
        }
    } else if (ahci_timed_out(ctx)) {
        kprint("[AHCI] IRQ command timed out.\n");
        ahci_irq_failure(ctx);
    }
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
}

static bool ahci_irq_busy(void *opaque) {
    struct ahci_port_ctx *ctx = opaque;
    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    bool busy = ctx->active || ctx->ncq_active_mask || ctx->pending_count;
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
    return busy;
}

/* Shared by every AHCI port, but only the selected boot disk is ever switched
 * to interrupts (irq_port), so the name tracks that disk's mode. */
static struct block_ops ahci_ops = {
    .name = "ahci-polled",
    .total_sectors = 0,
    .sync_io = ahci_sync_io,
    .submit_async = 0,
    .enable_irq = ahci_enable_irq,
    .submit_irq = ahci_submit_irq,
    .irq_tick = ahci_irq_tick,
    .irq_busy = ahci_irq_busy,
};

#ifdef EXO_AHCI_MSI_TEST
static struct ahci_port_ctx *msi_test_port;

bool ahci_msi_test_start(void) {
    uint8_t apic_id;
    if (!lapic_bsp_id(&apic_id)) return false;
    for (unsigned i = 0; i < port_count; i++) {
        struct ahci_port_ctx *ctx = &ahci_ports[i];
        uint8_t capability;
        if (!ctx->sectors || ctx->poisoned || block_candidate_is_active(&ahci_ops, ctx) ||
            !pci_find_capability(ctx->bdf, 5, &capability)) continue;
        if (!pci_enable_msi(ctx->bdf, capability, apic_id, AHCI_MSI_TEST_VECTOR))
            return false;
        uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
        msi_test_port = ctx;
        ctx->port[0x10 / 4] = UINT32_MAX;
        ctx->hba[0x08 / 4] = 1U << ctx->port_number;
        ctx->port[0x14 / 4] = (1U << 0) | AHCI_ERROR_BITS;
        ctx->hba[0x04 / 4] |= 1U << 1;
        bool started = ahci_start_command(ctx, 0x25, 0, 1, SECTOR_SIZE,
                                          ctx->bounce_phys, false);
        if (!started) {
            ctx->port[0x14 / 4] = 0;
            ctx->hba[0x04 / 4] &= ~(1U << 1);
            msi_test_port = 0;
        }
        exo_spin_unlock_irqrestore(&ctx->lock, flags);
        return started;
    }
    return false;
}

void ahci_msi_test_irq(void) {
    struct ahci_port_ctx *ctx = msi_test_port;
    if (!ctx) return;
    uint64_t flags = exo_spin_lock_irqsave(&ctx->lock);
    uint32_t status = ctx->port[0x10 / 4];
    ctx->port[0x14 / 4] = 0;
    ctx->hba[0x04 / 4] &= ~(1U << 1);
    ctx->port[0x10 / 4] = status;
    ctx->hba[0x08 / 4] = 1U << ctx->port_number;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    bool ok = !(status & AHCI_ERROR_BITS) && !ctx->port[0x30 / 4] &&
              !(ctx->port[0x20 / 4] & 0x21U) && !(ctx->port[0x38 / 4] & 1U) &&
              ctx->header->prdbc == SECTOR_SIZE;
    if (!ok) quarantine_port(ctx);
    msi_test_port = 0;
    exo_spin_unlock_irqrestore(&ctx->lock, flags);
    kprint(ok ? "[AHCI MSI TEST] PASS\n" : "[AHCI MSI TEST] FAIL\n");
}
#endif

static uint32_t ncq_max_depth(uint32_t cap, const uint16_t *id) {
    if (!(cap & (1U << 30)) || id[76] == UINT16_MAX ||
        !(id[76] & (1U << 8)) || id[75] == UINT16_MAX) return 0;
    uint32_t hba_slots = ((cap >> 8) & 31U) + 1U;
    uint32_t drive_slots = (id[75] & 31U) + 1U;
    return hba_slots < drive_slots ? hba_slots : drive_slots;
}

static bool identify_port(struct ahci_port_ctx *ctx, uint32_t cap) {
    if (!ahci_issue(ctx, 0xEC, 0, 0, SECTOR_SIZE, false)) return false;
    const uint16_t *id = (const uint16_t *)(uintptr_t)ctx->bounce_phys;
    uint64_t sectors = (uint64_t)id[100] | ((uint64_t)id[101] << 16) |
                       ((uint64_t)id[102] << 32) | ((uint64_t)id[103] << 48);
    uint32_t words = 256;
    if ((id[106] & 0xD000U) == 0x5000U)
        words = (uint32_t)id[117] | ((uint32_t)id[118] << 16);
    if ((id[0] & 0x8000U) || (id[49] & 0x300U) != 0x300U ||
        (id[83] & 0xE400U) != 0x6400U || words != SECTOR_SIZE / 2 ||
        sectors < EXOFS_END_LBA || sectors > (1ULL << 48)) return false;
    ctx->sectors = sectors;
    ctx->ncq_max_depth = ncq_max_depth(cap, id);
    return true;
}

static bool start_port(volatile uint32_t *port, volatile uint32_t *hba,
                       uint16_t bdf, uint8_t port_number, uint32_t cap) {
    if (port_count >= BLOCK_MAX_CANDIDATES || port[0x24 / 4] != 0x00000101U)
        return false;
    uint64_t frames[4]; /* command list, two table frames, bounce */
    for (unsigned i = 0; i < 4; i++) {
        frames[i] = pmm_alloc_frame();
        if (!frames[i]) {
            while (i) pmm_free_frame(frames[--i]);
            return false;
        }
        zero_frame(frames[i]);
    }
    uint64_t list = frames[0];
    struct ahci_port_ctx *ctx = &ahci_ports[port_count++];
    *ctx = (struct ahci_port_ctx){
        .port = port, .header = (void *)(uintptr_t)list,
        .tables = {(void *)(uintptr_t)frames[1], (void *)(uintptr_t)frames[2]},
        .bounce_phys = frames[3],
        .hba = hba, .bdf = bdf, .port_number = port_number,
        .lock = EXO_SPINLOCK_INIT,
    };
    for (uint32_t slot = 0; slot < AHCI_MAX_SLOTS; slot++) {
        uint64_t table = frames[1 + slot / AHCI_TABLES_PER_FRAME] +
                         (slot % AHCI_TABLES_PER_FRAME) * sizeof(struct ahci_command_table);
        ctx->header[slot].ctba = (uint32_t)table;
        ctx->header[slot].ctbau = (uint32_t)(table >> 32);
    }
    port[0x00 / 4] = (uint32_t)list;
    port[0x04 / 4] = (uint32_t)(list >> 32);
    port[0x08 / 4] = (uint32_t)(list + 1024);
    port[0x0C / 4] = (uint32_t)((list + 1024) >> 32);
    port[0x14 / 4] = 0;
    port[0x30 / 4] = UINT32_MAX;
    port[0x10 / 4] = UINT32_MAX;
    port[0x18 / 4] |= 1U << 4;
    port[0x18 / 4] |= 1U;
    if (!identify_port(ctx, cap) || !block_candidate_add(&ahci_ops, ctx)) return false;
    kprint("[AHCI] Polled DMA disk registered.\n");
    return true;
}

bool ahci_attach_controller(uint16_t bdf, uint32_t bar, uint32_t ports) {
    if (controller_count >= AHCI_MAX_CONTROLLERS) return false;
    uint64_t base = bar & ~0xFULL;
    uint64_t page = base & ~(PAGE_SIZE - 1);
    uint64_t virt = AHCI_DMA_VADDR + (uint64_t)controller_count++ * AHCI_CONTROLLER_STRIDE;
    uint64_t root = mmu_current_space();
    unsigned mapped = 0;
    for (; mapped < 3; mapped++) {
        if (!mmu_map_page(root, virt + (uint64_t)mapped * PAGE_SIZE,
                          page + (uint64_t)mapped * PAGE_SIZE,
                          MMU_MAP_READ | MMU_MAP_WRITE | MMU_MAP_NOCACHE)) {
            for (unsigned i = 0; i < mapped; i++)
                mmu_unmap_page(root, virt + (uint64_t)i * PAGE_SIZE);
            return false;
        }
    }
    volatile uint32_t *regs = (volatile uint32_t *)(uintptr_t)(virt + base - page);
    if (regs[0x24 / 4] & 1U) {
        regs[0x28 / 4] = (regs[0x28 / 4] & ~(1U << 3)) | (1U << 1);
        if (!wait_clear(&regs[0x28 / 4], (1U << 4) | 1U, AHCI_HANDOFF_TIMEOUT_US)) return false;
    }
    regs[0x04 / 4] = (regs[0x04 / 4] | (1U << 31)) & ~(1U << 1);
    if (!(regs[0x04 / 4] & (1U << 31))) return false;
    for (unsigned i = 0; i < 32; i++) {
        if (!(ports & (1U << i))) continue;
        volatile uint32_t *port = &regs[(AHCI_PORT_BASE + i * AHCI_PORT_STRIDE) / 4];
        if (!stop_port(port)) return false;
    }
    if (!pci_enable_bus_master(bdf)) return false;
    bool ok = true;
    for (unsigned i = 0; i < 32; i++) {
        if (!(ports & (1U << i))) continue;
        volatile uint32_t *port = &regs[(AHCI_PORT_BASE + i * AHCI_PORT_STRIDE) / 4];
        uint32_t ssts = port[0x28 / 4];
        if (!(ssts & 0x0FU)) continue;
        if ((ssts & 0x0FU) != 3 || ((ssts >> 8) & 0x0FU) != 1 ||
            !start_port(port, regs, bdf, (uint8_t)i, regs[0])) {
            kprint("[AHCI] Port cannot be safely inspected.\n");
            ok = false;
        }
    }
    return ok;
}
