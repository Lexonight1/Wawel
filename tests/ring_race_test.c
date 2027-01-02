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
#include "console/console_log.h"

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

/* A capability's ID in shared memory, one named after another as fast as they can be: the
 * reader must never see half of one with half of another. Each ID's high half is made
 * from its low one, and some low halves are 0, as a real ID's can be. */
static cap_id_t race_id(uint32_t i) {
    uint32_t low = (i % 4096) << 16;
    return (cap_id_t)((low ^ 0x5A5A0000) >> 1) << 32 | low;
}

static void *shared_cap_namer(void *shared) {
    for (uint32_t i = 0; i < 10 * ITEMS; i++) exo_shared_cap_name(shared, race_id(i));
    exo_shared_cap_name(shared, 1);
    return 0;
}

static void shared_cap_reader(void *shared) {
    cap_id_t id;
    unsigned seen = 0;
    while ((id = exo_shared_cap_read(shared)) != 1) {
        if (id == EXO_INVALID_CAP) continue;
        assert(id == race_id((uint32_t)id >> 16));
        seen++;
    }
    assert(seen);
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

/* The console log, with two writers at once, which no other ring here has, and a reader.
 * A writer's characters carry its number in the top bit and a count in the other seven.
 * The reader requires each writer's counts to follow on from one another, except across
 * text the log told it it had missed: a character taken before it was written, or after
 * it was written over, breaks the count. */
static void *log_writer(void *shared) {
    unsigned writer = *(const unsigned char *)shared;
    for (unsigned i = 0; i < ITEMS; i++) exo_console_log_put((char)(writer << 7 | (i & 0x7F)));
    return 0;
}

static uint64_t console_log_race(void) {
    static const unsigned char numbers[2] = {0, 1};
    pthread_t writers[2];
    for (int i = 0; i < 2; i++)
        assert(pthread_create(&writers[i], 0, log_writer, (void *)(uintptr_t)&numbers[i]) == 0);

    int next[2] = {-1, -1}; /* the count each writer's next character must carry; -1: any */
    uint64_t offset = 0, taken = 0, missed = 0;
    while (offset < 2 * ITEMS) {
        char piece[512];
        uint64_t from = offset;
        size_t count = exo_console_log_read(&offset, piece, sizeof(piece));
        if (offset - count != from) {
            missed += offset - count - from;
            next[0] = next[1] = -1;
        }
        for (size_t i = 0; i < count; i++) {
            unsigned writer = (unsigned char)piece[i] >> 7;
            int carried = piece[i] & 0x7F;
            assert(next[writer] < 0 || next[writer] == carried);
            next[writer] = (carried + 1) & 0x7F;
        }
        taken += count;
        if (!count) thrd_yield();
    }
    for (int i = 0; i < 2; i++) assert(pthread_join(writers[i], 0) == 0);
    assert(taken + missed == 2 * ITEMS);
    return missed;
}

int main(void) {
    static struct console_ring console;
    static struct exo_shared_cap shared_cap;
    static struct exo_fs_ring fs_ring;
    static struct exo_fs_pool_ring fs_pool;
    static struct block_cq cq;
    struct block_cq_producer unused;

    run_both_ends(console_producer, console_consumer, &console);
    run_both_ends(shared_cap_namer, shared_cap_reader, &shared_cap);
    run_both_ends(fs_ring_producer, fs_ring_consumer, &fs_ring);
    run_both_ends(fs_pool_producer, fs_pool_consumer, &fs_pool);
    block_cq_init(&cq, &unused);
    run_both_ends(block_cq_producer, block_cq_consumer, &cq);
    uint64_t missed = console_log_race();
    printf("ring race tests passed: four rings and a capability ID with two threads each, the console log with "
           "two writers and a reader (who was told of %llu characters it missed), no data race\n",
           (unsigned long long)missed);
    return 0;
}
