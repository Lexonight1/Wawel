#include <assert.h>
#include <stdint.h>
#include "user/sdk/exo_fs_ring.h"

int main(void) {
    struct exo_fs_ring ring = {0};
    uint32_t value = 0;
    assert(exo_fs_ring_pop(&ring, &value) == EXO_FS_RING_EMPTY);
    for (uint32_t i = 0; i < EXO_FS_RING_SLOTS; i++)
        assert(exo_fs_ring_push(&ring, i + 1) == EXO_FS_RING_OK);
    assert(exo_fs_ring_push(&ring, 99) == EXO_FS_RING_FULL);
    for (uint32_t i = 0; i < EXO_FS_RING_SLOTS; i++) {
        assert(exo_fs_ring_pop(&ring, &value) == EXO_FS_RING_OK);
        assert(value == i + 1);
    }
    assert(exo_fs_ring_pop(&ring, &value) == EXO_FS_RING_EMPTY);

    ring.head = UINT32_MAX - 3;
    ring.tail = ring.head;
    for (uint32_t i = 0; i < EXO_FS_RING_SLOTS; i++)
        assert(exo_fs_ring_push(&ring, i + 10) == EXO_FS_RING_OK);
    for (uint32_t i = 0; i < EXO_FS_RING_SLOTS; i++) {
        assert(exo_fs_ring_pop(&ring, &value) == EXO_FS_RING_OK);
        assert(value == i + 10);
    }
    ring.tail = ring.head + EXO_FS_RING_SLOTS + 1;
    assert(exo_fs_ring_push(&ring, 1) == EXO_FS_RING_CORRUPT);
    assert(exo_fs_ring_pop(&ring, &value) == EXO_FS_RING_CORRUPT);

    struct exo_fs_pool_ring pool = {.head = 54, .tail = 54};
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++)
        assert(exo_fs_pool_push(&pool, i + 1) == EXO_FS_RING_OK);
    assert(exo_fs_pool_push(&pool, 99) == EXO_FS_RING_FULL);
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        assert(exo_fs_pool_pop(&pool, &value) == EXO_FS_RING_OK);
        assert(value == i + 1);
    }
    assert(exo_fs_pool_pop(&pool, &value) == EXO_FS_RING_EMPTY);
    pool.tail = 56;
    assert(exo_fs_pool_push(&pool, 1) == EXO_FS_RING_CORRUPT);
    return 0;
}
