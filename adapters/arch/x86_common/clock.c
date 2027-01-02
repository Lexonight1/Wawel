#include "clock.h"

/* The TSC is calibrated against PIT channel 2, which needs no interrupts and exists on
 * every PC and in QEMU under both KVM and TCG. CPUID leaves 0x15/0x16 would give the
 * frequency directly but only on recent Intel CPUs, so that path would be the one the
 * tests rarely run. */
#define PIT_HZ           1193182ULL
#define PIT_CH2_DATA     0x42
#define PIT_COMMAND      0x43
#define PIT_CH2_ONE_SHOT 0xB0 /* channel 2, low then high byte, mode 0, binary */
#define SPEAKER_PORT     0x61
#define SPEAKER_GATE     0x01 /* channel 2 counts while set */
#define SPEAKER_DATA     0x02 /* drives the speaker; kept clear */
#define SPEAKER_OUT2     0x20 /* channel 2 output: high once the count has run out */
#define WINDOW_COUNT     11932U /* about 10 ms of PIT ticks */
#define WINDOWS          3
/* The clock cannot bound its own calibration. A port read takes at least tens of
 * nanoseconds, so this many is far longer than the window on any machine. */
#define WINDOW_POLL_LIMIT 50000000U
/* 50 MHz to 20 GHz. A result outside it means a broken PIT or TSC, not a real CPU. */
#define MIN_CYCLES_PER_US 50ULL
#define MAX_CYCLES_PER_US 20000ULL

#ifdef EXO_TSC_UNIT_TEST
uint8_t tsc_test_inb(uint16_t port);
void tsc_test_outb(uint16_t port, uint8_t value);
uint64_t tsc_test_rdtsc(void);
#define inb tsc_test_inb
#define outb tsc_test_outb
#define rdtsc tsc_test_rdtsc
#else
#include "port_io.h"

static inline uint64_t rdtsc(void) {
    uint32_t low, high;
    __asm__ volatile ("lfence; rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}
#endif

static uint64_t cycles_per_us;
static uint64_t first_cycle;

/* TSC cycles that pass while PIT channel 2 counts WINDOW_COUNT down, or 0 if it never
 * finishes. */
static uint64_t measure_window(void) {
    outb(SPEAKER_PORT, (uint8_t)((inb(SPEAKER_PORT) & ~SPEAKER_DATA) | SPEAKER_GATE));
    outb(PIT_COMMAND, PIT_CH2_ONE_SHOT);
    outb(PIT_CH2_DATA, (uint8_t)WINDOW_COUNT);
    outb(PIT_CH2_DATA, (uint8_t)(WINDOW_COUNT >> 8));
    uint64_t start = rdtsc();
    for (uint32_t polls = 0; polls < WINDOW_POLL_LIMIT; polls++) {
        if (inb(SPEAKER_PORT) & SPEAKER_OUT2) return rdtsc() - start;
    }
    return 0;
}

bool arch_clock_init(void) {
    /* Anything that interrupts a window (an SMI, or the host descheduling a virtual CPU)
     * only makes it look longer, so the shortest of a few is the closest to the truth. */
    uint64_t shortest = UINT64_MAX;
    for (int i = 0; i < WINDOWS; i++) {
        uint64_t cycles = measure_window();
        if (cycles == 0) return false;
        if (cycles < shortest) shortest = cycles;
    }
    /* cycles per second = shortest * PIT_HZ / WINDOW_COUNT */
    uint64_t per_us = shortest * PIT_HZ / ((uint64_t)WINDOW_COUNT * 1000000ULL);
    if (per_us < MIN_CYCLES_PER_US || per_us > MAX_CYCLES_PER_US) return false;
    cycles_per_us = per_us;
    first_cycle = rdtsc();
    return true;
}

uint64_t arch_clock_us(void) {
    return (rdtsc() - first_cycle) / cycles_per_us;
}

uint64_t arch_clock_cycles_per_us(void) {
    return cycles_per_us;
}
