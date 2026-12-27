#ifndef _PORTS_OUTBOUND_BLOCK_CQ_H_
#define _PORTS_OUTBOUND_BLOCK_CQ_H_

#include <stdint.h>

#define BLOCK_CQ_SLOTS 64U
/* Most requests one completion queue may have in flight. The kernel sizes its
 * request pool so every filesystem worker can reach this limit at once. */
#define BLOCK_PER_CQ_LIMIT 32U
#define BLOCK_REQ_WRITE 1U
#define BLOCK_ASYNC_EIO (-5)
#define BLOCK_ASYNC_EAGAIN (-11)
#define BLOCK_ASYNC_EINVAL (-22)
#define BLOCK_ASYNC_ENOTSUP (-95)

struct user_block_req {
    uint64_t lba;
    uint64_t buf_vaddr;
    uint32_t sector_count;
    uint32_t caller_tag;
    uint32_t flags;
    uint32_t reserved;
};

struct block_cqe {
    uint32_t caller_tag;
    int32_t status;
    uint32_t bytes;
    uint32_t flags;
};

struct block_cq {
    uint32_t head;
    uint32_t tail;
    uint32_t capacity;
    uint32_t dropped;
    struct block_cqe entries[BLOCK_CQ_SLOTS];
};

_Static_assert(sizeof(struct block_cq) <= 4096, "block completion queue exceeds one page");

/* Kernel-owned state; producer calls must be serialized. */
struct block_cq_producer {
    uint32_t head;
    uint32_t tail;
    uint32_t reserved;
};

enum block_cq_result {
    BLOCK_CQ_OK,
    BLOCK_CQ_EMPTY,
    BLOCK_CQ_FULL,
    BLOCK_CQ_CORRUPT,
};

static inline void block_cq_init(struct block_cq *cq, struct block_cq_producer *producer) {
    *producer = (struct block_cq_producer){0};
    __atomic_store_n(&cq->head, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&cq->tail, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&cq->capacity, BLOCK_CQ_SLOTS, __ATOMIC_RELAXED);
    __atomic_store_n(&cq->dropped, 0, __ATOMIC_RELAXED);
}

static inline enum block_cq_result block_cq_refresh(struct block_cq *cq,
                                                    struct block_cq_producer *producer) {
    uint32_t head = __atomic_load_n(&cq->head, __ATOMIC_ACQUIRE);
    uint32_t used = producer->tail - producer->head;
    if (__atomic_load_n(&cq->capacity, __ATOMIC_RELAXED) != BLOCK_CQ_SLOTS ||
        __atomic_load_n(&cq->tail, __ATOMIC_RELAXED) != producer->tail ||
        used > BLOCK_CQ_SLOTS || producer->reserved > BLOCK_CQ_SLOTS - used ||
        head - producer->head > used) return BLOCK_CQ_CORRUPT;
    producer->head = head;
    return BLOCK_CQ_OK;
}

static inline enum block_cq_result block_cq_cancel(struct block_cq_producer *producer) {
    if (!producer->reserved) return BLOCK_CQ_CORRUPT;
    producer->reserved--;
    return BLOCK_CQ_OK;
}

static inline enum block_cq_result block_cq_reserve(struct block_cq *cq,
                                                     struct block_cq_producer *producer) {
    enum block_cq_result result = block_cq_refresh(cq, producer);
    if (result != BLOCK_CQ_OK) return result;
    if (producer->tail - producer->head + producer->reserved == BLOCK_CQ_SLOTS)
        return BLOCK_CQ_FULL;
    producer->reserved++;
    return BLOCK_CQ_OK;
}

static inline enum block_cq_result block_cq_publish(struct block_cq *cq,
                                                     struct block_cq_producer *producer,
                                                     struct block_cqe entry) {
    enum block_cq_result result = block_cq_refresh(cq, producer);
    if (result != BLOCK_CQ_OK || !producer->reserved) return BLOCK_CQ_CORRUPT;
    cq->entries[producer->tail % BLOCK_CQ_SLOTS] = entry;
    producer->reserved--;
    producer->tail++;
    __atomic_store_n(&cq->tail, producer->tail, __ATOMIC_RELEASE);
    return BLOCK_CQ_OK;
}

static inline enum block_cq_result block_cq_pop(struct block_cq *cq, struct block_cqe *entry) {
    uint32_t head = __atomic_load_n(&cq->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&cq->tail, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&cq->capacity, __ATOMIC_RELAXED) != BLOCK_CQ_SLOTS ||
        tail - head > BLOCK_CQ_SLOTS)
        return BLOCK_CQ_CORRUPT;
    if (tail == head) return BLOCK_CQ_EMPTY;
    *entry = cq->entries[head % BLOCK_CQ_SLOTS];
    __atomic_store_n(&cq->head, head + 1U, __ATOMIC_RELEASE);
    return BLOCK_CQ_OK;
}

#endif
