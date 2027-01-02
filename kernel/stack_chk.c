#include <stdint.h>
#include <stdbool.h>
#include "console.h"
#include "context.h"
#include "entropy.h"

uintptr_t __stack_chk_guard = (uintptr_t)0x595E9FBD1B72A300ULL;

/* The kernel's entropy pool: 128 bits that everything random at boot is folded into, and
 * that never leave the kernel. What is handed out, to the kernel's own stack canary and
 * to tasks that ask (SYS_ENTROPY), is SipHash-2-4 of a running count under the pool as
 * its key: a keyed function whose outputs give away neither the key nor each other.
 * (Aumasson and Bernstein, "SipHash: a fast short-input PRF", 2012.)
 *
 * It matters that the outputs do not lead back. The pool used to be mixed with an
 * invertible function and its mixed value handed out as it was. A task given such a
 * value could have run the mixing backwards to the pool, and on a machine whose
 * hardware randomness is a seed that runs out (RISC-V) from there to the canary of the
 * kernel and of every other task. */
static uint64_t pool[2] = {0x243F6A8885A308D3ULL, 0x13198A2E03707344ULL};
static uint64_t drawn; /* values handed out so far */

static inline uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static inline uint64_t rotate_left(uint64_t x, unsigned bits) {
    return x << bits | x >> (64 - bits);
}

/* SipHash-2-4 of the eight bytes of `message`, taken low byte first, under a 128-bit key. */
__attribute__((no_stack_protector))
static uint64_t siphash(const uint64_t key[2], uint64_t message) {
    uint64_t v0 = key[0] ^ 0x736f6d6570736575ULL, v1 = key[1] ^ 0x646f72616e646f6dULL;
    uint64_t v2 = key[0] ^ 0x6c7967656e657261ULL, v3 = key[1] ^ 0x7465646279746573ULL;
#define SIPROUND do {                                                                   \
        v0 += v1; v1 = rotate_left(v1, 13); v1 ^= v0; v0 = rotate_left(v0, 32);          \
        v2 += v3; v3 = rotate_left(v3, 16); v3 ^= v2;                                    \
        v0 += v3; v3 = rotate_left(v3, 21); v3 ^= v0;                                    \
        v2 += v1; v1 = rotate_left(v1, 17); v1 ^= v2; v2 = rotate_left(v2, 32);          \
    } while (0)
    /* The message is one whole block; the last block holds only its length, 8 bytes. */
    const uint64_t blocks[2] = {message, 8ULL << 56};
    for (int i = 0; i < 2; i++) {
        v3 ^= blocks[i];
        SIPROUND; SIPROUND;
        v0 ^= blocks[i];
    }
    v2 ^= 0xff;
    SIPROUND; SIPROUND; SIPROUND; SIPROUND;
#undef SIPROUND
    return v0 ^ v1 ^ v2 ^ v3;
}

/* Fold 64 bits into the pool. Each half is changed by a function that can be undone, so
 * no two samples are ever folded to the same pool: two samples of 64 unknown bits fill it. */
__attribute__((no_stack_protector))
static void absorb(uint64_t sample) {
    pool[0] = splitmix64(pool[0] ^ sample);
    pool[1] = splitmix64(pool[1] + pool[0]);
}

__attribute__((no_stack_protector))
void exo_entropy_mix(uint64_t sample) {
    absorb(sample ^ arch_entropy_counter());
}

__attribute__((no_stack_protector))
uint64_t exo_get_random64(void) {
    uint64_t hw_rand = 0;
    absorb(arch_entropy_counter());
    if (arch_entropy_hardware(&hw_rand)) absorb(hw_rand);
    return siphash(pool, drawn++);
}

__attribute__((no_stack_protector))
void stack_chk_init(void) {
    uint64_t hw_rand = 0;
    exo_entropy_mix((uintptr_t)&__stack_chk_guard);

    if (arch_entropy_hardware(&hw_rand)) {
        exo_entropy_mix(hw_rand);
    } else {
#ifdef ALLOW_WEAK_ENTROPY
        kprint("[SECURITY WARNING] No hardware random generator; stack canary is NOT cryptographically strong!\n");
#else
        kprint("[SECURITY PANIC] No hardware random generator; halting (build with -DALLOW_WEAK_ENTROPY to override).\n");
        arch_halt_forever();
#endif
    }
    __stack_chk_guard = (uintptr_t)(exo_get_random64() & ~0xFFULL);
}

__attribute__((noreturn, no_stack_protector))
void __stack_chk_fail(void) {
    kprint("\n*** KERNEL STACK SMASHING DETECTED (__stack_chk_fail) ***\nSystem halted.\n");
    arch_halt_forever();
}
