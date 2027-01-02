/* Host test of the 32-bit PC's segment descriptors and task-state segments, read as the
 * CPU reads them (Intel SDM, volume 3, "Segment Descriptors" and "32-Bit Task-State
 * Segment"). What a wrong one lets through does not show in a boot: a port open to every
 * task, say. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../adapters/arch/x86_32/gdt.c"

static uint32_t this_cpu;
uint32_t arch_cpu_id(void) { return this_cpu; }

struct segment { uint32_t base, limit; unsigned type, privilege; bool memory, present, wide; };

static struct segment read_descriptor(unsigned selector) {
    assert(selector + 7U <= loaded.limit);
    uint32_t low, high;
    memcpy(&low, (const uint8_t *)(uintptr_t)loaded.base + selector, 4);
    memcpy(&high, (const uint8_t *)(uintptr_t)loaded.base + selector + 4, 4);
    uint32_t limit = (low & 0xFFFF) | (high & 0xF0000);
    return (struct segment){
        .base = low >> 16 | (high & 0xFF) << 16 | (high & 0xFF000000),
        .limit = high >> 23 & 1 ? limit << 12 | 0xFFF : limit,
        .type = high >> 8 & 0xF, .memory = high >> 12 & 1, .privilege = high >> 13 & 3,
        .present = high >> 15 & 1, .wide = high >> 22 & 1,
    };
}

/* All of memory, for code that may be read (type 10) or data that may be written (2). */
static void require_flat(unsigned selector, unsigned type, unsigned privilege) {
    struct segment s = read_descriptor(selector);
    assert(s.base == 0 && s.limit == UINT32_MAX && s.present && s.memory && s.wide);
    assert(s.type == type && s.privilege == privilege);
}

int main(void) {
    assert((USER_CS & 3) == 3 && (USER_DS & 3) == 3);
    uint32_t tables[EXO_MAX_CPUS], states[EXO_MAX_CPUS];
    static uint32_t data[EXO_MAX_CPUS];
    for (uint32_t cpu = 0; cpu < EXO_MAX_CPUS; cpu++) {
        uint32_t stack = 0x00200000 + cpu * 0x1000;
        if (cpu) gdt_init_cpu(cpu, stack);
        else gdt_init(stack);
        tables[cpu] = loaded.base;
        uint8_t null[8] = {0};
        assert(!memcmp((const void *)(uintptr_t)loaded.base, null, 8));
        require_flat(0x08, 10, 0);
        require_flat(0x10, 2, 0);
        require_flat(USER_CS & ~3, 10, 3);
        require_flat(USER_DS & ~3, 2, 3);

        struct segment state = read_descriptor(GDT_TSS);
        assert(state.type == 9 && !state.memory && state.present && state.privilege == 0);
        assert(state.limit == 103);
        states[cpu] = state.base;
        const uint8_t *tss_bytes = (const uint8_t *)(uintptr_t)state.base;
        uint32_t esp0, ss0;
        uint16_t ports;
        memcpy(&esp0, tss_bytes + 4, 4);
        memcpy(&ss0, tss_bytes + 8, 4);
        memcpy(&ports, tss_bytes + 102, 2);
        assert(esp0 == stack && ss0 == 0x10);
        assert(ports > state.limit); /* no map of the ports: each is closed to user mode */

        /* This CPU's own data, for the kernel alone. */
        unsigned loads = gs_loads;
        x86_set_gs(cpu, &data[cpu]);
        struct segment own = read_descriptor(GDT_CPU_DATA);
        assert(own.base == (uint32_t)(uintptr_t)&data[cpu] && own.limit >= 63 && own.memory && own.present);
        assert(own.type == 2 && own.privilege == 0 && gs_loads == loads + 1);

        /* The stack of the next trap, on the CPU that asks. */
        this_cpu = cpu;
        tss_set_kernel_stack(0x00300000 + cpu);
        memcpy(&esp0, tss_bytes + 4, 4);
        assert(esp0 == 0x00300000 + cpu);
    }
    for (uint32_t cpu = 1; cpu < EXO_MAX_CPUS; cpu++)
        assert(tables[cpu] != tables[cpu - 1] && states[cpu] != states[cpu - 1]);
    /* The first CPU's are still its own. */
    uint32_t esp0;
    memcpy(&esp0, (const uint8_t *)(uintptr_t)states[0] + 4, 4);
    assert(esp0 == 0x00300000);
    /* A CPU there is no room for changes nothing. */
    struct gdtr before = loaded;
    gdt_init_cpu(EXO_MAX_CPUS, 1);
    this_cpu = EXO_MAX_CPUS;
    tss_set_kernel_stack(1);
    assert(!memcmp(&before, &loaded, sizeof(loaded)));
    puts("32-bit PC descriptor tests passed");
    return 0;
}
