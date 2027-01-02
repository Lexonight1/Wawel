/* Host test of the kernel's entropy pool (kernel/stack_chk.c): the keyed function in
 * front of it against reference values, and what the pool hands out. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void kprint(const char *text) { (void)text; }
void arch_halt_forever(void) { abort(); }
/* The architecture's two sources, as the test sets them. */
static uint64_t counter, hardware_value;
static bool hardware_present;
static unsigned hardware_calls;
uint64_t arch_entropy_counter(void) { return counter++; }
_Bool arch_entropy_hardware(uint64_t *out) {
    hardware_calls++;
    if (hardware_present) *out = hardware_value++;
    return hardware_present;
}

#include "../kernel/stack_chk.c"

enum { DRAWS = 4096 };
static uint64_t drawn_values[DRAWS];

static int by_value(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* Put the pool and the sources back as they are at boot. */
static void reboot(void) {
    pool[0] = 0x243F6A8885A308D3ULL;
    pool[1] = 0x13198A2E03707344ULL;
    drawn = 0;
    counter = 1000;
    hardware_value = 0x1234;
    hardware_present = true;
    hardware_calls = 0;
}

/* SipHash-2-4 of eight bytes, against OpenSSL's (openssl mac ... SIPHASH, size 8). The
 * first is also row 8 of the reference implementation's table for key 00 01 .. 0f. */
static void test_siphash(void) {
    assert(siphash((const uint64_t[]){0x0706050403020100ULL, 0x0f0e0d0c0b0a0908ULL},
                   0x0706050403020100ULL) == 0x93f5f5799a932462ULL);
    assert(siphash((const uint64_t[]){0x8899aabbccddeeffULL, 0x0011223344556677ULL},
                   0x67452301efbeaddeULL) == 0x94dbb0c1112a968cULL);
    assert(siphash((const uint64_t[]){0, 0}, 0) == 0xe849e8bb6ffe2567ULL);
}

static void test_values_handed_out(void) {
    reboot();
    uint64_t key_before[2] = {pool[0], pool[1]};
    for (unsigned i = 0; i < DRAWS; i++) {
        drawn_values[i] = exo_get_random64();
        /* The pool itself never leaves, in whole or in half. */
        assert(drawn_values[i] != pool[0] && drawn_values[i] != pool[1]);
    }
    assert(hardware_calls == DRAWS && (pool[0] != key_before[0] || pool[1] != key_before[1]));
    qsort(drawn_values, DRAWS, sizeof(drawn_values[0]), by_value);
    for (unsigned i = 1; i < DRAWS; i++) assert(drawn_values[i] != drawn_values[i - 1]);

    /* The same boot gives the same values: nothing else feeds the pool. */
    reboot();
    uint64_t first = exo_get_random64(), second = exo_get_random64();
    reboot();
    assert(exo_get_random64() == first && exo_get_random64() == second && first != second);

    /* One bit of difference in what was folded in changes every value after it. */
    reboot();
    exo_entropy_mix(1);
    uint64_t with_one = exo_get_random64();
    reboot();
    exo_entropy_mix(3);
    assert(exo_get_random64() != with_one);
    reboot();
    hardware_value ^= 1ULL << 63;
    assert(exo_get_random64() != first);
}

/* A machine whose hardware randomness is a seed that runs out (RISC-V): the values keep
 * coming, all different, and a value says nothing about the next. Nothing but the count
 * and the counter changes between two draws here, so the pool as it was is known to the
 * test, which is what a task that could invert the output would have. */
static void test_after_the_seed_runs_out(void) {
    reboot();
    exo_entropy_mix(42);
    (void)exo_get_random64();
    hardware_present = false;
    for (unsigned i = 0; i < DRAWS; i++) drawn_values[i] = exo_get_random64();
    qsort(drawn_values, DRAWS, sizeof(drawn_values[0]), by_value);
    for (unsigned i = 1; i < DRAWS; i++) assert(drawn_values[i] != drawn_values[i - 1]);

    /* What the old pool did, which a task could run backwards: the value handed out
     * was the pool passed through a function with an inverse. Here a value is not the
     * pool under that function, for either half. */
    uint64_t value = exo_get_random64();
    assert(value != splitmix64(pool[0] + 0x9E3779B97F4A7C15ULL) &&
           value != splitmix64(pool[1] + 0x9E3779B97F4A7C15ULL));
    /* A sample changes both halves of the pool, and the order of two samples matters. */
    uint64_t a[2], b[2];
    reboot(); memcpy(b, pool, sizeof(b));
    absorb(5);
    assert(pool[0] != b[0] && pool[1] != b[1]);
    absorb(9); memcpy(a, pool, sizeof(a));
    reboot(); absorb(9); absorb(5); memcpy(b, pool, sizeof(b));
    assert(a[0] != b[0] && a[1] != b[1]);
}

/* The canary is taken from the pool and keeps a zero low byte; boot refuses to go on
 * without hardware randomness. */
static void test_stack_canary(void) {
    reboot();
    stack_chk_init();
    uintptr_t first = __stack_chk_guard;
    assert(first != (uintptr_t)0x595E9FBD1B72A300ULL && (first & 0xFF) == 0 && hardware_calls == 2);
    stack_chk_init();
    assert(__stack_chk_guard != first && (__stack_chk_guard & 0xFF) == 0);
}

int main(void) {
    test_siphash();
    test_values_handed_out();
    test_after_the_seed_runs_out();
    test_stack_canary();
    puts("entropy pool tests passed");
    return 0;
}
