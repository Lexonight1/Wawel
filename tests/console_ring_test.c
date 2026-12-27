/* Host test of the console input ring's two operations. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "console_ring.h"

int main(void) {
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
