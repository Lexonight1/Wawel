#ifndef _LIBOS_EXO_FS_RING_H_
#define _LIBOS_EXO_FS_RING_H_

#include <stdint.h>
#include "exo_fs.h"
#include "exo_shared_cap.h"

#define EXO_FS_RING_SLOTS 8U
#define EXO_FS_POOL_SLOTS 28U

struct exo_fs_ring {
    uint32_t head;
    uint32_t tail;
    uint32_t slots[EXO_FS_RING_SLOTS];
};

struct exo_fs_channel {
    struct exo_fs_ring requests;
    struct exo_fs_ring replies;
    struct exo_fs_msg message;
};

_Static_assert(sizeof(struct exo_fs_channel) <= ARCH_PAGE_SIZE, "filesystem channel exceeds one frame");

struct exo_fs_pool_ring {
    uint32_t head;
    uint32_t tail;
    uint32_t slots[EXO_FS_POOL_SLOTS];
};

struct __attribute__((aligned(64))) exo_fs_desc {
    uint32_t sequence;
    uint32_t op;
    int32_t status;
    uint32_t length;
    uint64_t offset;
    uint64_t trusted_principal;
    uint64_t trusted_group;
    uint32_t total_size;
    uint32_t reserved;
    char name[64];
};

struct exo_fs_pool_channel {
    struct exo_fs_pool_ring requests;
    struct exo_fs_pool_ring replies;
    uint32_t attach_progress;
    uint32_t failed;
    uint32_t worker_armed;
    struct exo_shared_cap req_doorbell_cap; /* named by the worker */
    cap_id_t resp_doorbell_cap;
    cap_id_t frame_caps[EXO_FS_POOL_SLOTS];
    struct exo_fs_desc slots[EXO_FS_POOL_SLOTS];
};

_Static_assert(sizeof(struct exo_fs_desc) == 128, "filesystem descriptor must occupy 128 bytes");
_Static_assert(sizeof(struct exo_fs_pool_channel) <= ARCH_PAGE_SIZE, "filesystem pool channel exceeds one frame");

enum exo_fs_ring_result {
    EXO_FS_RING_OK,
    EXO_FS_RING_EMPTY,
    EXO_FS_RING_FULL,
    EXO_FS_RING_CORRUPT
};

static inline enum exo_fs_ring_result exo_fs_ring_push(struct exo_fs_ring *ring, uint32_t value) {
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    uint32_t used = tail - head;
    if (used > EXO_FS_RING_SLOTS) return EXO_FS_RING_CORRUPT;
    if (used == EXO_FS_RING_SLOTS) return EXO_FS_RING_FULL;
    ring->slots[tail % EXO_FS_RING_SLOTS] = value;
    __atomic_store_n(&ring->tail, tail + 1, __ATOMIC_RELEASE);
    return EXO_FS_RING_OK;
}

static inline enum exo_fs_ring_result exo_fs_ring_pop(struct exo_fs_ring *ring, uint32_t *value) {
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    uint32_t used = tail - head;
    if (used > EXO_FS_RING_SLOTS) return EXO_FS_RING_CORRUPT;
    if (used == 0) return EXO_FS_RING_EMPTY;
    *value = ring->slots[head % EXO_FS_RING_SLOTS];
    __atomic_store_n(&ring->head, head + 1, __ATOMIC_RELEASE);
    return EXO_FS_RING_OK;
}

static inline enum exo_fs_ring_result exo_fs_pool_push(struct exo_fs_pool_ring *ring, uint32_t value) {
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    if (head >= EXO_FS_POOL_SLOTS * 2 || tail >= EXO_FS_POOL_SLOTS * 2)
        return EXO_FS_RING_CORRUPT;
    uint32_t used = (tail + EXO_FS_POOL_SLOTS * 2 - head) % (EXO_FS_POOL_SLOTS * 2);
    if (used > EXO_FS_POOL_SLOTS) return EXO_FS_RING_CORRUPT;
    if (used == EXO_FS_POOL_SLOTS) return EXO_FS_RING_FULL;
    ring->slots[tail % EXO_FS_POOL_SLOTS] = value;
    __atomic_store_n(&ring->tail, (tail + 1) % (EXO_FS_POOL_SLOTS * 2), __ATOMIC_RELEASE);
    return EXO_FS_RING_OK;
}

static inline enum exo_fs_ring_result exo_fs_pool_pop(struct exo_fs_pool_ring *ring, uint32_t *value) {
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    if (head >= EXO_FS_POOL_SLOTS * 2 || tail >= EXO_FS_POOL_SLOTS * 2)
        return EXO_FS_RING_CORRUPT;
    uint32_t used = (tail + EXO_FS_POOL_SLOTS * 2 - head) % (EXO_FS_POOL_SLOTS * 2);
    if (used > EXO_FS_POOL_SLOTS) return EXO_FS_RING_CORRUPT;
    if (used == 0) return EXO_FS_RING_EMPTY;
    *value = ring->slots[head % EXO_FS_POOL_SLOTS];
    __atomic_store_n(&ring->head, (head + 1) % (EXO_FS_POOL_SLOTS * 2), __ATOMIC_RELEASE);
    return EXO_FS_RING_OK;
}

#endif
