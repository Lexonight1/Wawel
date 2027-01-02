#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXO_AHCI_UNIT_TEST
/* Waits of four clock readings: the clock below advances a microsecond each time it is read. */
#define AHCI_STOP_TIMEOUT_US 4ULL
#define AHCI_HANDOFF_TIMEOUT_US 4ULL
#define AHCI_COMMAND_TIMEOUT_US 4ULL
#include "../adapters/arch/x86_common/ahci_dma.c"

static volatile uint32_t registers[32], hba[32];
static struct ahci_command_header header[AHCI_MAX_SLOTS];
static struct ahci_command_table tables0[AHCI_TABLES_PER_FRAME], tables1[AHCI_TABLES_PER_FRAME];
static _Alignas(4096) uint8_t bounce[4096], page1[4096], page2[4096];
static unsigned sequence;

struct result {
    unsigned data_done;
    unsigned completed;
    unsigned order;
    int status;
};

void kprint(const char *text) { (void)text; }
uint64_t arch_clock_us(void) { static uint64_t now; return now++; }
uint64_t arch_irq_save(void) { return 0; }
void arch_irq_restore(uint64_t flags) { (void)flags; }
/* MSI set-up is not under test: the driver's operations table still names it. */
bool lapic_bsp_id(uint8_t *id) { (void)id; abort(); }
bool pci_find_capability(uint16_t bdf, uint8_t id, uint8_t *offset) { (void)bdf; (void)id; (void)offset; abort(); }
bool pci_enable_msi(uint16_t bdf, uint8_t capability, uint8_t apic_id, uint8_t vector) {
    (void)bdf; (void)capability; (void)apic_id; (void)vector; abort();
}
void arch_cpu_pause(void) {}
void ahci_test_clear_errors(volatile uint32_t *port) {
    port[0x10 / 4] = 0;
    port[0x30 / 4] = 0;
}
/* PxSACT and PxCI are write-1-to-set on hardware; plain memory needs an OR. */
void ahci_test_issue_ncq(volatile uint32_t *port, uint32_t tag) {
    port[0x34 / 4] |= tag;
    port[0x38 / 4] |= tag;
}

static bool data_done(void *opaque) {
    struct result *r = opaque;
    r->data_done++;
    return true;
}

static void complete(void *opaque, int status) {
    struct result *r = opaque;
    r->completed++;
    r->order = ++sequence;
    r->status = status;
}

static struct ahci_port_ctx reset_ctx(void) {
    memset((void *)registers, 0, sizeof(registers));
    memset((void *)hba, 0, sizeof(hba));
    memset(header, 0, sizeof(header));
    memset(tables0, 0, sizeof(tables0));
    memset(tables1, 0, sizeof(tables1));
    sequence = 0;
    return (struct ahci_port_ctx){
        .port = registers, .hba = hba, .header = header, .tables = {tables0, tables1},
        .bounce_phys = (uintptr_t)bounce, .sectors = EXOFS_END_LBA,
        .lock = EXO_SPINLOCK_INIT, .irq_active = true,
    };
}

static struct block_irq_req request(struct result *result, bool write) {
    return (struct block_irq_req){
        .lba = EXOFS_BASE_LBA, .sector_count = 1, .is_write = write,
        .segment_count = 1, .segments = {{(uintptr_t)page1, 512}},
        .data_done = data_done, .complete = complete, .context = result,
    };
}

static void finish_dma(struct ahci_port_ctx *ctx);

/* The device finished the given NCQ tags: Set Device Bits FIS, then interrupt. */
static void finish_ncq(uint32_t tags) {
    registers[0x34 / 4] &= ~tags;
    registers[0x38 / 4] &= ~tags;
    registers[0x10 / 4] |= 1U << 3;
    ahci_irq_handler();
}

static struct ahci_port_ctx ncq_ctx(uint32_t valid_mask) {
    struct ahci_port_ctx ctx = reset_ctx();
    ctx.ncq_valid_mask = valid_mask;
    return ctx;
}

static void test_ncq(void) {
    /* Two tags: the third read queues, completions are per tag, a freed tag is reused. */
    struct ahci_port_ctx ctx = ncq_ctx(0x3);
    irq_port = &ctx;
    struct result r[3] = {{0}};
    struct block_irq_req read[3];
    for (unsigned i = 0; i < 3; i++) {
        read[i] = request(&r[i], false);
        read[i].lba = EXOFS_BASE_LBA + i;
        assert(ahci_submit_irq(&ctx, &read[i]) == BLOCK_OK);
    }
    assert(!ctx.active && ctx.ncq_active_mask == 0x3 && ctx.pending_count == 1);
    assert(registers[0x34 / 4] == 0x3 && registers[0x38 / 4] == 0x3);
    assert(header[1].flags == 5U && header[1].prdtl == 1 &&
           tables0[1].cfis[2] == 0x60 && tables0[1].cfis[3] == 1 &&
           tables0[1].cfis[4] == (uint8_t)(EXOFS_BASE_LBA + 1) && tables0[1].cfis[7] == 0x40 &&
           tables0[1].cfis[12] == 1U << 3 && tables0[0].cfis[12] == 0 &&
           tables0[1].prdt[0].dba == (uint32_t)(uintptr_t)page1 && tables0[1].prdt[0].dbc == 511);
    registers[0x10 / 4] = 1U << 3;
    ahci_irq_handler(); /* Interrupt with no tag finished: nothing completes. */
    assert(!r[0].completed && !r[1].completed && ctx.ncq_active_mask == 0x3);
    finish_ncq(0x2);
    assert(r[1].completed == 1 && r[1].status == BLOCK_OK && !r[0].completed);
    assert(ctx.ncq_active_mask == 0x3 && ctx.ncq_slots[1].req == &read[2] && !ctx.pending_count);
    assert(tables0[1].cfis[4] == (uint8_t)(EXOFS_BASE_LBA + 2));
    finish_ncq(0x3); /* PRDBC is left at zero: it must not be checked for queued commands. */
    assert(r[0].completed == 1 && r[2].completed == 1 && r[0].status == BLOCK_OK &&
           !ctx.ncq_active_mask && !ctx.poisoned);

    /* Tag 17 lives in the second table frame; two segments become two PRDT entries. */
    ctx = ncq_ctx(1U << 17);
    irq_port = &ctx;
    r[0] = (struct result){0};
    read[0] = request(&r[0], false);
    read[0].sector_count = 2;
    read[0].segment_count = 2;
    read[0].segments[1] = (struct block_irq_segment){(uintptr_t)page2, 512};
    assert(ahci_submit_irq(&ctx, &read[0]) == BLOCK_OK && ctx.ncq_active_mask == 1U << 17);
    assert(header[17].prdtl == 2 && tables1[1].cfis[2] == 0x60 && tables1[1].cfis[3] == 2 &&
           tables1[1].cfis[12] == 17U << 3 &&
           tables1[1].prdt[1].dba == (uint32_t)(uintptr_t)page2 && tables1[1].prdt[1].dbc == 511);
    finish_ncq(1U << 17);
    assert(r[0].completed == 1);

    /* Strict FIFO: a write waits for the queue to drain and holds back the read behind it. */
    ctx = ncq_ctx(UINT32_MAX);
    irq_port = &ctx;
    struct result first = {0}, w = {0}, behind = {0};
    struct block_irq_req first_read = request(&first, false);
    struct block_irq_req write = request(&w, true);
    struct block_irq_req behind_read = request(&behind, false);
    assert(ahci_submit_irq(&ctx, &first_read) == BLOCK_OK);
    assert(ahci_submit_irq(&ctx, &write) == BLOCK_OK);
    assert(ahci_submit_irq(&ctx, &behind_read) == BLOCK_OK);
    assert(ctx.ncq_active_mask == 0x1 && !ctx.active && ctx.pending_count == 2);
    finish_ncq(0x1);
    assert(first.completed == 1 && ctx.active == &write && !ctx.ncq_active_mask &&
           ctx.pending_count == 1 && tables0[0].cfis[2] == 0x35 && !registers[0x34 / 4]);
    finish_dma(&ctx);
    assert(ctx.flushing && !w.completed && !ctx.ncq_active_mask);
    registers[0x38 / 4] = 0;
    ahci_irq_handler();
    assert(w.completed == 1 && w.status == BLOCK_OK && w.order == 2);
    assert(!ctx.active && ctx.ncq_active_mask == 0x1 && tables0[0].cfis[2] == 0x60);
    finish_ncq(0x1);
    assert(behind.completed == 1 && behind.order == 3);

    /* A read that needs the bounce frame is not queued, and waits like a write. */
    ctx = ncq_ctx(UINT32_MAX);
    irq_port = &ctx;
    first = (struct result){0};
    behind = (struct result){0};
    first_read = request(&first, false);
    behind_read = request(&behind, false);
    behind_read.segment_count = 2;
    behind_read.segments[0] = (struct block_irq_segment){(uintptr_t)&page1[4095], 1};
    behind_read.segments[1] = (struct block_irq_segment){(uintptr_t)page2, 511};
    assert(ahci_submit_irq(&ctx, &first_read) == BLOCK_OK);
    assert(ahci_submit_irq(&ctx, &behind_read) == BLOCK_OK && ctx.pending_count == 1);
    finish_ncq(0x1);
    assert(ctx.active == &behind_read && ctx.issued_bounce && tables0[0].cfis[2] == 0x25);
    finish_dma(&ctx);
    assert(behind.completed == 1 && !ctx.active);

    /* An error fails every outstanding tag and everything pending. */
    ctx = ncq_ctx(0x3);
    irq_port = &ctx;
    for (unsigned i = 0; i < 3; i++) {
        r[i] = (struct result){0};
        read[i] = request(&r[i], false);
        assert(ahci_submit_irq(&ctx, &read[i]) == BLOCK_OK);
    }
    registers[0x10 / 4] = 1U << 30;
    ahci_irq_handler();
    assert(ctx.poisoned && ctx.command_engine_stopped && !ctx.ncq_active_mask && !ctx.pending_count);
    for (unsigned i = 0; i < 3; i++) assert(r[i].completed == 1 && r[i].status == BLOCK_ERR_IO);
    assert(ahci_submit_irq(&ctx, &read[0]) == BLOCK_ERR_IO);

    /* While the engine will not stop, outstanding tags keep their frames. */
    ctx = ncq_ctx(0x3);
    irq_port = &ctx;
    for (unsigned i = 0; i < 2; i++) {
        r[i] = (struct result){0};
        read[i] = request(&r[i], false);
        assert(ahci_submit_irq(&ctx, &read[i]) == BLOCK_OK);
    }
    registers[0x18 / 4] = (1U << 15) | 1U;
    registers[0x10 / 4] = 1U << 30;
    ahci_irq_handler();
    assert(ctx.poisoned && !ctx.command_engine_stopped && ctx.ncq_active_mask == 0x3 &&
           !r[0].completed && !r[1].completed);
    registers[0x18 / 4] &= ~(1U << 15);
    ahci_irq_tick(&ctx);
    assert(!ctx.ncq_active_mask && r[0].status == BLOCK_ERR_IO && r[1].completed == 1);

    /* Each tag has its own timeout. */
    ctx = ncq_ctx(0x3);
    irq_port = &ctx;
    for (unsigned i = 0; i < 2; i++) {
        r[i] = (struct result){0};
        read[i] = request(&r[i], false);
        assert(ahci_submit_irq(&ctx, &read[i]) == BLOCK_OK);
    }
    ctx.ncq_slots[1].ticks = AHCI_TIMEOUT_TICKS - 1;
    ahci_irq_tick(&ctx);
    assert(ctx.poisoned && r[0].completed == 1 && r[1].completed == 1 &&
           r[1].status == BLOCK_ERR_IO);
}

static void finish_dma(struct ahci_port_ctx *ctx) {
    registers[0x38 / 4] = 0;
    header[0].prdbc = ctx->issued_bytes;
    ahci_irq_handler();
}

int main(void) {
    struct ahci_port_ctx ctx = reset_ctx();
    irq_port = &ctx;
    struct result write_result = {0}, read_result = {0};
    struct block_irq_req write = request(&write_result, true);
    struct block_irq_req read = request(&read_result, false);
    memset(page1, 0x31, sizeof(page1));
    memset(page2, 0x72, sizeof(page2));
    write.segment_count = 2;
    write.segments[0] = (struct block_irq_segment){(uintptr_t)&page1[4095], 1};
    write.segments[1] = (struct block_irq_segment){(uintptr_t)page2, 511};
    read.segments[0].phys_addr = (uintptr_t)page2;
    assert(ahci_submit_irq(&ctx, &write) == BLOCK_OK);
    assert(ctx.issued_bounce && bounce[0] == 0x31 && bounce[1] == 0x72);
    assert(ahci_submit_irq(&ctx, &read) == BLOCK_OK && ctx.pending_count == 1);
    ahci_irq_handler();
    assert(!write_result.completed && ctx.active == &write);
    finish_dma(&ctx);
    assert(write_result.data_done == 1 && !write_result.completed);
    assert(ctx.flushing && tables0[0].cfis[2] == 0xEA && header[0].prdtl == 0);
    registers[0x38 / 4] = 0;
    ahci_irq_handler();
    assert(write_result.completed == 1 && write_result.status == BLOCK_OK &&
           write_result.order == 1 && ctx.active == &read && !ctx.issued_bounce);
    assert(tables0[0].prdt[0].dba == (uint32_t)(uintptr_t)page2 && tables0[0].cfis[2] == 0x25);
    finish_dma(&ctx);
    assert(read_result.completed == 1 && read_result.status == BLOCK_OK &&
           read_result.order == 2 && !ctx.active);

    ctx = reset_ctx();
    irq_port = &ctx;
    read_result = (struct result){0};
    read = request(&read_result, false);
    read.segment_count = 2;
    read.segments[0] = (struct block_irq_segment){(uintptr_t)&page1[4095], 1};
    read.segments[1] = (struct block_irq_segment){(uintptr_t)page2, 511};
    assert(ahci_submit_irq(&ctx, &read) == BLOCK_OK && ctx.issued_bounce);
    memset(bounce, 0xA7, 512);
    finish_dma(&ctx);
    assert(read_result.completed == 1 && read_result.status == BLOCK_OK &&
           page1[4095] == 0xA7 && page2[510] == 0xA7);

    ctx = reset_ctx();
    irq_port = &ctx;
    struct result active_result = {0}, queued_result = {0};
    struct block_irq_req active = request(&active_result, false);
    struct block_irq_req queued = request(&queued_result, false);
    assert(ahci_submit_irq(&ctx, &active) == BLOCK_OK);
    assert(ahci_submit_irq(&ctx, &queued) == BLOCK_OK);
    registers[0x18 / 4] = (1U << 15) | 1U;
    registers[0x10 / 4] = 1U << 30;
    ahci_irq_handler();
    assert(ctx.poisoned && !ctx.command_engine_stopped && ctx.active == &active);
    assert(!active_result.completed && queued_result.completed == 1 &&
           queued_result.status == BLOCK_ERR_IO);
    ahci_irq_tick(&ctx);
    assert(!active_result.completed);
    registers[0x18 / 4] &= ~(1U << 15);
    ahci_irq_tick(&ctx);
    assert(active_result.completed == 1 && active_result.status == BLOCK_ERR_IO);

    ctx = reset_ctx();
    irq_port = &ctx;
    active_result = (struct result){0};
    active = request(&active_result, false);
    assert(ahci_submit_irq(&ctx, &active) == BLOCK_OK);
    ctx.ticks = AHCI_TIMEOUT_TICKS - 1;
    ahci_irq_tick(&ctx);
    assert(ctx.poisoned && ctx.command_engine_stopped &&
           active_result.completed == 1 && active_result.status == BLOCK_ERR_IO);

    ctx = reset_ctx();
    active_result = (struct result){0};
    active = request(&active_result, false);
    assert(ahci_submit_irq(&ctx, &active) == BLOCK_OK);
    for (unsigned i = 0; i < AHCI_FIFO_SIZE; i++)
        assert(ahci_submit_irq(&ctx, &active) == BLOCK_OK);
    assert(ahci_submit_irq(&ctx, &active) == BLOCK_ERR_AGAIN);

    test_ncq();
    return 0;
}
