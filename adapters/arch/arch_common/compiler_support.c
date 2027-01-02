#include <stddef.h>
#include <stdint.h>

/* The functions GCC calls of its own accord, even in freestanding code: memset() and
 * memcpy() for a structure it clears or copies, and the libgcc routines for operations
 * the target has no instruction for. Which of them it calls depends on the target: the
 * PC's kernel and programs never needed any, RISC-V ones do. An architecture that needs
 * them names this file's object in its arch.mk, for the kernel and for user programs.
 * The build's -fno-tree-loop-distribute-patterns keeps the loops below from being turned
 * back into calls to themselves. */

void *memset(void *dst, int value, size_t len) {
    uint8_t *d = dst;
    for (size_t i = 0; i < len; i++) d[i] = (uint8_t)value;
    return dst;
}

void *memcpy(void *restrict dst, const void *restrict src, size_t len) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0; i < len; i++) d[i] = s[i];
    return dst;
}

/* __builtin_ctzll(): the number of zero bits below the lowest set bit of a 64-bit value
 * that is not zero. RV64 without the Zbb extension has no instruction for it. */
int __ctzdi2(uint64_t value) {
    int count = 0;
    while (!(value & 1)) {
        value >>= 1;
        count++;
    }
    return count;
}
