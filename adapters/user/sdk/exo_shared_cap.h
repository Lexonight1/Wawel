#ifndef _LIBOS_EXO_SHARED_CAP_H_
#define _LIBOS_EXO_SHARED_CAP_H_

#include <stdint.h>
#include "cap.h"

/* A capability's ID in memory that two tasks share: one of them names it, the other reads
 * it. An ID is 64 bits, and a CPU with registers of 32 has no instruction that stores or
 * loads it whole, so it is kept as two halves, on every machine alike, with a count that
 * is odd while they are being written.
 *
 * A reader takes the count, the halves and the count again. If it took a half of a newer
 * ID, it sees the second time that the count has moved. So it returns an ID that was
 * named, or EXO_INVALID_CAP: nothing is named yet (the page was empty), or an ID is being
 * named at this moment. Only one task names. */
struct exo_shared_cap {
    uint32_t turn;
    uint32_t low;
    uint32_t high;
};

static inline void exo_shared_cap_name(struct exo_shared_cap *shared, cap_id_t cap) {
    uint32_t turn = __atomic_load_n(&shared->turn, __ATOMIC_RELAXED);
    __atomic_store_n(&shared->turn, turn + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&shared->low, (uint32_t)cap, __ATOMIC_RELEASE);
    __atomic_store_n(&shared->high, (uint32_t)(cap >> 32), __ATOMIC_RELEASE);
    __atomic_store_n(&shared->turn, turn + 2, __ATOMIC_RELEASE);
}

static inline cap_id_t exo_shared_cap_read(const struct exo_shared_cap *shared) {
    uint32_t turn = __atomic_load_n(&shared->turn, __ATOMIC_ACQUIRE);
    uint32_t low = __atomic_load_n(&shared->low, __ATOMIC_ACQUIRE);
    uint32_t high = __atomic_load_n(&shared->high, __ATOMIC_ACQUIRE);
    if (turn % 2 || __atomic_load_n(&shared->turn, __ATOMIC_RELAXED) != turn) return EXO_INVALID_CAP;
    return (cap_id_t)high << 32 | low;
}

#endif /* !_LIBOS_EXO_SHARED_CAP_H_ */
