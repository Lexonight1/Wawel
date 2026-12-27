/* Each shared-memory ring with its two ends on two threads, under ThreadSanitizer. The
 * other host tests run a ring's two ends one after the other on one thread, which checks
 * what the ring holds and not how its ends are ordered against each other. Here the
 * sanitizer watches every access both threads make. It reports
 *
 *   - an index or handshake field that one end writes and the other reads without an
 *     atomic operation: what a plain or `volatile` field is;
 *   - an index published or read with too weak an ordering: a relaxed store or load
 *     makes no "happens before" between the two ends, so the plain accesses to the
 *     slots that the index was meant to order are then reported as racing.
 *
 * What it cannot see is an ordering that no plain access hangs on (a handshake field
 * stored relaxed), and it runs on the host's CPU, so it proves the code asks for the
 * ordering, not that another CPU's instructions deliver it. */
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <threads.h> /* thrd_yield(); <sched.h> on this include path is the kernel's scheduler */
#include <string.h>
#include "console_ring.h"
#include "exo_fs_ring.h"
#include "block_cq.h"

enum { ITEMS = 200000 };

/* Run one end on a second thread while the other runs here. */
static void run_both_ends(void *(*producer)(void *), void (*consumer)(void *), void *shared) {
    pthread_t thread;
    assert(pthread_create(&thread, 0, producer, shared) == 0);
    consumer(shared);
    assert(pthread_join(thread, 0) == 0);
}

/* The console input ring, handshake included: the producer announces itself and waits
 * for the consumer's doorbell to be named; the consumer shuts the ring down when it has
 * every character. */
static void *console_producer(void *shared) {
    struct console_ring *ring = shared;
    console_ring_announce_producer(ring, 7);
    while (console_ring_bell(ring) == 0) thrd_yield();
    for (unsigned i = 0; i < ITEMS; i++)
        while (!console_ring_put(ring, (char)i)) thrd_yield();
    while (!console_ring_is_shut_down(ring)) thrd_yield();
    return 0;
}

static void console_consumer(void *shared) {
    struct console_ring *ring = shared;
    while (console_ring_producer(ring) == 0) thrd_yield();
    assert(console_ring_producer(ring) == 7);
    console_ring_name_bell(ring, 99);
    for (unsigned i = 0; i < ITEMS; i++) {
        char ch;
        while (!console_ring_take(ring, &ch)) thrd_yield();
        assert(ch == (char)i);
    }
    console_ring_shut_down(ring);
}

/* The filesystem's two rings: slot numbers from the router to a worker and back. */
static void *fs_ring_producer(void *shared) {
    struct exo_fs_ring *ring = shared;
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum exo_fs_ring_result result;
        while ((result = exo_fs_ring_push(ring, i)) == EXO_FS_RING_FULL) thrd_yield();
        assert(result == EXO_FS_RING_OK);
    }
    return 0;
}

static void fs_ring_consumer(void *shared) {
    struct exo_fs_ring *ring = shared;
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum exo_fs_ring_result result;
        uint32_t value = 0;
        while ((result = exo_fs_ring_pop(ring, &value)) == EXO_FS_RING_EMPTY) thrd_yield();
        assert(result == EXO_FS_RING_OK && value == i);
    }
}

static void *fs_pool_producer(void *shared) {
    struct exo_fs_pool_ring *ring = shared;
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum exo_fs_ring_result result;
        while ((result = exo_fs_pool_push(ring, i)) == EXO_FS_RING_FULL) thrd_yield();
        assert(result == EXO_FS_RING_OK);
    }
    return 0;
}

static void fs_pool_consumer(void *shared) {
    struct exo_fs_pool_ring *ring = shared;
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum exo_fs_ring_result result;
        uint32_t value = 0;
        while ((result = exo_fs_pool_pop(ring, &value)) == EXO_FS_RING_EMPTY) thrd_yield();
        assert(result == EXO_FS_RING_OK && value == i);
    }
}

/* The disk completion queue: the kernel publishes, a filesystem worker pops. */
static void *block_cq_producer(void *shared) {
    struct block_cq *cq = shared;
    struct block_cq_producer producer = {0}; /* the queue was set up before the threads began */
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum block_cq_result result;
        while ((result = block_cq_reserve(cq, &producer)) == BLOCK_CQ_FULL) thrd_yield();
        assert(result == BLOCK_CQ_OK);
        assert(block_cq_publish(cq, &producer, (struct block_cqe){.caller_tag = i, .bytes = 512}) == BLOCK_CQ_OK);
    }
    return 0;
}

static void block_cq_consumer(void *shared) {
    struct block_cq *cq = shared;
    for (uint32_t i = 0; i < ITEMS; i++) {
        enum block_cq_result result;
        struct block_cqe entry;
        while ((result = block_cq_pop(cq, &entry)) == BLOCK_CQ_EMPTY) thrd_yield();
        assert(result == BLOCK_CQ_OK && entry.caller_tag == i && entry.bytes == 512);
    }
}

int main(void) {
    static struct console_ring console;
    static struct exo_fs_ring fs_ring;
    static struct exo_fs_pool_ring fs_pool;
    static struct block_cq cq;
    struct block_cq_producer unused;

    run_both_ends(console_producer, console_consumer, &console);
    run_both_ends(fs_ring_producer, fs_ring_consumer, &fs_ring);
    run_both_ends(fs_pool_producer, fs_pool_consumer, &fs_pool);
    block_cq_init(&cq, &unused);
    run_both_ends(block_cq_producer, block_cq_consumer, &cq);
    puts("ring race tests passed: four rings, two threads each, no data race");
    return 0;
}
