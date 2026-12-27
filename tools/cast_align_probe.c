/* Not part of the system. A cast that raises alignment, which the build must refuse: the
 * Makefile's check-cast-align compiles this file with the kernel's flags on every build
 * and stops if the compiler accepts it. */
#include <stdint.h>

uint64_t cast_align_probe(const uint8_t *bytes) {
    return *(const uint64_t *)bytes;
}
