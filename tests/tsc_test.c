/* Host test of the TSC calibration against a simulated PIT channel 2. */
#include <assert.h>
#include <stdint.h>
#define EXO_TSC_UNIT_TEST
#include "../adapters/arch/x86_common/clock.c"

static uint64_t now;            /* simulated TSC */
static uint64_t cycles_per_read; /* TSC cycles that pass per port read */
static uint64_t window_cycles;   /* how long channel 2 takes to count down */
static uint64_t window_start;
static uint64_t stall_next;      /* extra delay injected into the next window only */
static unsigned windows;
static bool pit_dead;
static uint8_t speaker = SPEAKER_DATA; /* speaker initially driven: calibration must clear it */

uint64_t tsc_test_rdtsc(void) { return now; }
void tsc_test_outb(uint16_t port, uint8_t value) {
    if (port == SPEAKER_PORT) speaker = value & (SPEAKER_GATE | SPEAKER_DATA); /* OUT2 is read-only */
    if (port == PIT_COMMAND) assert(value == PIT_CH2_ONE_SHOT);
    if (port == PIT_CH2_DATA) { /* the second data byte starts the count */
        static unsigned bytes;
        static uint8_t low;
        if (bytes++ % 2 == 0) { low = value; return; }
        assert((((unsigned)value << 8) | low) == WINDOW_COUNT);
        assert((speaker & SPEAKER_GATE) && !(speaker & SPEAKER_DATA));
        window_start = now + stall_next;
        now += stall_next;
        stall_next = 0;
        windows++;
    }
}
uint8_t tsc_test_inb(uint16_t port) {
    assert(port == SPEAKER_PORT);
    now += cycles_per_read;
    bool done = !pit_dead && now - window_start >= window_cycles;
    return (uint8_t)(speaker | (done ? SPEAKER_OUT2 : 0));
}

/* The TSC cycles a real PIT would take for the window at `mhz`. */
static uint64_t window_at(uint64_t mhz) {
    return mhz * 1000000ULL * WINDOW_COUNT / PIT_HZ;
}

int main(void) {
    /* A 3 GHz TSC, read finely enough to resolve the window. */
    cycles_per_read = 3000;
    window_cycles = window_at(3000);
    assert(arch_clock_init() && windows == WINDOWS);
    assert(arch_clock_cycles_per_us() >= 2999 && arch_clock_cycles_per_us() <= 3001);
    uint64_t t0 = arch_clock_us();
    now += 3000ULL * 1500;
    assert(arch_clock_us() - t0 >= 1499 && arch_clock_us() - t0 <= 1501);
    uint64_t deadline = exo_clock_deadline_us(100);
    assert(!exo_clock_passed(deadline));
    now += 3000ULL * 100;
    assert(exo_clock_passed(deadline));

    /* One window is stretched, as when the host deschedules the CPU: the shortest wins. */
    stall_next = window_at(3000) / 2;
    assert(arch_clock_init());
    assert(arch_clock_cycles_per_us() >= 2999 && arch_clock_cycles_per_us() <= 3001);

    /* A PIT whose output never rises cannot calibrate anything. */
    pit_dead = true;
    cycles_per_read = 1;
    assert(!arch_clock_init());
    pit_dead = false;

    /* Results no real CPU produces are refused: 10 MHz and 50 GHz. */
    cycles_per_read = 10;
    window_cycles = window_at(10);
    assert(!arch_clock_init());
    cycles_per_read = 50000;
    window_cycles = window_at(50000);
    assert(!arch_clock_init());

    /* The ends of the accepted range. */
    cycles_per_read = 10;
    window_cycles = window_at(60);
    assert(arch_clock_init() && arch_clock_cycles_per_us() >= 59 && arch_clock_cycles_per_us() <= 61);
    return 0;
}
