#include "entropy.h"
#include "csr.h"
#include "machine.h"

uint64_t arch_entropy_counter(void) {
    return riscv_time();
}

/* The machine's random bits are the seed the firmware leaves in the device tree
 * (/chosen/rng-seed, 32 bytes from QEMU). They are handed out eight bytes at a time and
 * each byte only once: it is cleared in the tree as it is taken, and when the seed is
 * used up there is no hardware randomness left to give. */
bool arch_entropy_hardware(uint64_t *out) {
    static uint32_t taken;
    const struct fdt *fdt = riscv_fdt();
    uint32_t len = 0;
    const uint8_t *seed = fdt ? fdt_property(fdt, fdt_node(fdt, "/chosen"), "rng-seed", &len) : 0;
    if (!seed || len < sizeof(*out) || taken > len - sizeof(*out)) return false;

    /* The tree is the kernel's own copy of RAM by now; only this function writes to it. */
    uint8_t *bytes = (uint8_t *)(uintptr_t)seed + taken;
    uint64_t value = 0;
    for (unsigned i = 0; i < sizeof(*out); i++) {
        value = value << 8 | bytes[i];
        bytes[i] = 0;
    }
    taken += sizeof(*out);
    *out = value;
    return true;
}
