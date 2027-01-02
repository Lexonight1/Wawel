/* Host test of the console input ring's two operations, and of the capability ID that lies
 * in it and in the filesystem's channel (exo_shared_cap.h). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "console_ring.h"

/* Every ID comes back whole, and nothing comes back where none is named. */
static void test_shared_cap(void) {
    const cap_id_t ids[] = {0x10000, 0x1000000000000000, 0x7FFFFFFFFFFFFFFF, 0xFFFFFFFF, 0x100000000,
                            0x12345678ABCD0007, 1};
    struct exo_shared_cap shared = {0};
    assert(exo_shared_cap_read(&shared) == EXO_INVALID_CAP); /* an empty page */
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        exo_shared_cap_name(&shared, ids[i]);
        assert(exo_shared_cap_read(&shared) == ids[i]);
        assert(exo_shared_cap_read(&shared) == ids[i]);
    }
    /* Stopped on the way to naming another: neither the old one nor half of the new. */
    shared.turn++;
    assert(exo_shared_cap_read(&shared) == EXO_INVALID_CAP);
    shared.low = 7;
    assert(exo_shared_cap_read(&shared) == EXO_INVALID_CAP);
    /* The count begins again and means the same. */
    shared.turn = UINT32_MAX - 1;
    exo_shared_cap_name(&shared, 0x200000003);
    assert(shared.turn == 0 && exo_shared_cap_read(&shared) == 0x200000003);
}

int main(void) {
    test_shared_cap();

    /* The ring between two guard areas: nothing outside buf is read or written. */
    struct { char before[64]; struct console_ring ring; char after[64]; } page;
    memset(&page, 0x5A, sizeof(page));
    struct console_ring *ring = &page.ring;
    ring->head = ring->tail = 0;
    char ch;

    assert(!console_ring_take(ring, &ch));                       /* empty */
    for (int i = 0; i < CONSOLE_RING_SIZE - 1; i++) assert(console_ring_put(ring, (char)i));
    assert(!console_ring_put(ring, 'x'));                         /* full: one slot stays free */
    for (int i = 0; i < CONSOLE_RING_SIZE - 1; i++)
        assert(console_ring_take(ring, &ch) && ch == (char)i);    /* in order */
    assert(!console_ring_take(ring, &ch));

    /* Across the end of the buffer. */
    for (int round = 0; round < 3 * CONSOLE_RING_SIZE; round++) {
        assert(console_ring_put(ring, (char)round) && console_ring_put(ring, (char)(round + 1)));
        assert(console_ring_take(ring, &ch) && ch == (char)round);
        assert(console_ring_take(ring, &ch) && ch == (char)(round + 1));
    }
    assert(ring->head < CONSOLE_RING_SIZE && ring->tail < CONSOLE_RING_SIZE);

    /* Indices the other end has overwritten with nonsense stay inside the buffer. */
    ring->head = 0xFFFFFF07U;
    ring->tail = 0x80000005U;
    assert(console_ring_take(ring, &ch) && ring->tail == 6);
    assert(console_ring_put(ring, 'q') && ring->head == 8 && ring->buf[7] == 'q');
    for (unsigned i = 0; i < sizeof(page.before); i++)
        assert(page.before[i] == 0x5A && page.after[i] == 0x5A);

    puts("console ring tests passed");
    return 0;
}
