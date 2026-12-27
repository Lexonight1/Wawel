#include <assert.h>
#include <stdint.h>

#include "block_cq.h"

int main(void) {
    struct block_cq cq = {0};
    struct block_cq_producer producer;
    struct block_cqe entry;
    block_cq_init(&cq, &producer);
    assert(block_cq_pop(&cq, &entry) == BLOCK_CQ_EMPTY);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){0}) == BLOCK_CQ_CORRUPT);
    assert(block_cq_cancel(&producer) == BLOCK_CQ_CORRUPT);
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_cancel(&producer) == BLOCK_CQ_OK);
    for (uint32_t i = 0; i < BLOCK_CQ_SLOTS; i++)
        assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_FULL);
    for (uint32_t i = 0; i < BLOCK_CQ_SLOTS; i++)
        assert(block_cq_publish(&cq, &producer,
                                (struct block_cqe){i, -(int32_t)i, 512, 0}) == BLOCK_CQ_OK);
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_FULL);
    for (uint32_t i = 0; i < BLOCK_CQ_SLOTS; i++) {
        assert(block_cq_pop(&cq, &entry) == BLOCK_CQ_OK);
        assert(entry.caller_tag == i && entry.status == -(int32_t)i && entry.bytes == 512);
    }
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){99, -5, 0, 1}) == BLOCK_CQ_OK);
    assert(block_cq_pop(&cq, &entry) == BLOCK_CQ_OK && entry.caller_tag == 99);

    block_cq_init(&cq, &producer);
    producer.head = producer.tail = cq.head = cq.tail = UINT32_MAX;
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){1, 0, 512, 0}) == BLOCK_CQ_OK);
    assert(cq.tail == 0 && block_cq_pop(&cq, &entry) == BLOCK_CQ_OK && cq.head == 0);

    block_cq_init(&cq, &producer);
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    cq.head = 1;
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){0}) == BLOCK_CQ_CORRUPT);
    cq.head = 0;
    cq.tail = 1;
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){0}) == BLOCK_CQ_CORRUPT);
    cq.tail = 0;
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){0}) == BLOCK_CQ_OK);
    return 0;
}
