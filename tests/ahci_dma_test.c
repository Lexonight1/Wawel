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

static volatile uint32_t registers[32];
static struct ahci_command_header header;
static struct ahci_command_table table;
static uint8_t transfer_buffer[512];
static _Alignas(uint16_t) uint8_t dma_buffer[4096];
static int behavior;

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

void ahci_test_clear_errors(volatile uint32_t *port) {
    port[0x10 / 4] = 0;
    port[0x30 / 4] = 0;
}
void ahci_test_issue_ncq(volatile uint32_t *port, uint32_t tag) { (void)port; (void)tag; }

void arch_cpu_pause(void) {
    if (behavior == 1 || behavior == 3) {
        header.prdbc = behavior == 1 ? 512 : 256;
        registers[0x38 / 4] = 0;
    } else if (behavior == 2) {
        registers[0x10 / 4] = 1U << 30;
    } else if (behavior == 4) {
        registers[0x30 / 4] = 1U << 10;
    }
}

static struct ahci_port_ctx reset_ctx(void) {
    memset((void *)registers, 0, sizeof(registers));
    memset(&header, 0, sizeof(header));
    memset(&table, 0, sizeof(table));
    behavior = 0;
    return (struct ahci_port_ctx){
        .port = registers, .header = &header, .tables = {&table},
        .bounce_phys = 0x100000, .lock = EXO_SPINLOCK_INIT,
    };
}

int main(void) {
    uint16_t identify[256] = {0};
    uint32_t cap = (1U << 30) | (31U << 8);
    assert(ncq_max_depth(cap, identify) == 0);
    identify[76] = 1U << 8;
    identify[75] = 15;
    assert(ncq_max_depth(cap, identify) == 16);
    assert(ncq_max_depth((1U << 30) | (3U << 8), identify) == 4);
    assert(ncq_max_depth(31U << 8, identify) == 0);
    identify[75] = UINT16_MAX;
    assert(ncq_max_depth(cap, identify) == 0);
    identify[75] = 31;
    identify[76] = UINT16_MAX;
    assert(ncq_max_depth(cap, identify) == 0);

    struct ahci_port_ctx ctx = reset_ctx();
    memset(dma_buffer, 0, sizeof(dma_buffer));
    uint16_t *disk_id = (uint16_t *)dma_buffer;
    disk_id[49] = 0x300;
    disk_id[75] = 7;
    disk_id[76] = 1U << 8;
    disk_id[83] = 0x6400;
    disk_id[100] = EXOFS_END_LBA;
    ctx.bounce_phys = (uintptr_t)dma_buffer;
    behavior = 1;
    assert(identify_port(&ctx, cap));
    assert(ctx.ncq_max_depth == 8);

    ctx = reset_ctx();
    behavior = 1;
    assert(ahci_issue(&ctx, 0x35, 0x123456789ABCULL, 1, 512, true));
    assert(!ctx.poisoned && header.flags == (5U | (1U << 6)) && header.prdtl == 1);
    assert(table.prdt[0].dba == 0x100000 && table.prdt[0].dbc == 511);
    assert(table.cfis[2] == 0x35 && table.cfis[4] == 0xBC &&
           table.cfis[5] == 0x9A && table.cfis[6] == 0x78 &&
           table.cfis[8] == 0x56 && table.cfis[9] == 0x34 && table.cfis[10] == 0x12);

    ctx = reset_ctx();
    assert(ahci_start_command(&ctx, 0x35, 7, 1, 512, 0x200200, true));
    assert(table.prdt[0].dba == 0x200200 && table.prdt[0].dbau == 0 && table.prdt[0].dbc == 511);
    ctx = reset_ctx();
    assert(!ahci_start_command(&ctx, 0x35, 7, 1, 512, 0x200201, true));
    assert(!ahci_start_command(&ctx, 0x35, 7, 1, 512, 0x200e02, true));
    assert(!ahci_start_command(&ctx, 0x35, 7, 1, 512, PMM_MAX_PHYS, true));
    assert(!ctx.poisoned && registers[0x38 / 4] == 0);

    ctx = reset_ctx();
    behavior = 2;
    registers[0x18 / 4] = 1U;
    registers[0x14 / 4] = UINT32_MAX;
    assert(!ahci_issue(&ctx, 0x25, 0, 1, 512, false));
    assert(ctx.poisoned && ctx.command_engine_stopped && registers[0x38 / 4] == 1);
    assert(!(registers[0x18 / 4] & 1U) && registers[0x14 / 4] == 0);
    table.cfis[2] = 0xFE;
    assert(!ahci_issue(&ctx, 0x25, 1, 1, 512, false));
    assert(table.cfis[2] == 0xFE && registers[0x38 / 4] == 1);

    ctx = reset_ctx();
    assert(!ahci_issue(&ctx, 0x25, 0, 1, 512, false));
    assert(ctx.poisoned && registers[0x38 / 4] == 1 && ctx.bounce_phys == 0x100000);
    ctx = reset_ctx();
    behavior = 3;
    assert(!ahci_issue(&ctx, 0x25, 0, 1, 512, false));
    assert(ctx.poisoned);
    ctx = reset_ctx();
    registers[0x34 / 4] = 1;
    assert(!ahci_issue(&ctx, 0x25, 0, 1, 512, false) && ctx.poisoned);

    ctx = reset_ctx();
    registers[0x18 / 4] = (1U << 15) | 1U;
    behavior = 2;
    assert(!ahci_issue(&ctx, 0x25, 0, 1, 512, false));
    assert(ctx.poisoned && !ctx.command_engine_stopped &&
           !(registers[0x18 / 4] & 1U) && (registers[0x18 / 4] & (1U << 15)) &&
           (registers[0x10 / 4] & (1U << 30)) && registers[0x38 / 4] == 1);

    for (behavior = 0; behavior <= 4; behavior += 2) {
        int fault = behavior;
        ctx = reset_ctx();
        behavior = fault;
        ctx.sectors = EXOFS_END_LBA;
        ctx.bounce_phys = (uintptr_t)dma_buffer;
        memset(transfer_buffer, 0xA5, sizeof(transfer_buffer));
        memset(dma_buffer, 0x5A, sizeof(dma_buffer));
        assert((uintptr_t)transfer_buffer < PMM_MAX_PHYS);
        assert(ahci_sync_io(&ctx, EXOFS_BASE_LBA, 1,
                            (uintptr_t)transfer_buffer, false) == BLOCK_ERR_IO);
        assert(ctx.poisoned);
        assert(ahci_sync_io(&ctx, EXOFS_BASE_LBA, 1,
                            (uintptr_t)transfer_buffer, true) == BLOCK_ERR_IO);
        for (unsigned i = 0; i < sizeof(transfer_buffer); i++)
            assert(transfer_buffer[i] == 0xA5);
        for (unsigned i = 0; i < sizeof(dma_buffer); i++)
            assert(dma_buffer[i] == 0x5A);
    }

    ctx = reset_ctx();
    ctx.poisoned = true;
    ctx.sectors = EXOFS_END_LBA;
    ctx.bounce_phys = (uintptr_t)dma_buffer;
    memset(transfer_buffer, 0xA5, sizeof(transfer_buffer));
    memset(dma_buffer, 0x5A, sizeof(dma_buffer));
    assert((uintptr_t)transfer_buffer < PMM_MAX_PHYS);
    assert(ahci_sync_io(&ctx, EXOFS_BASE_LBA, 1,
                        (uintptr_t)transfer_buffer, true) == BLOCK_ERR_IO);
    for (unsigned i = 0; i < sizeof(dma_buffer); i++) assert(dma_buffer[i] == 0x5A);
    return 0;
}
