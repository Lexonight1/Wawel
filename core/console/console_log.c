#include "console/console_log.h"

/* One slot for each character kept: the character in the low byte, and above it a tag
 * for the lap of the ring it was written in. A writer takes a position with one atomic
 * add and then writes that position's slot with one atomic store; the two are not one
 * step, so between them the slot still holds the character of the lap before. The tag
 * is how a reader tells: a slot whose tag is not its position's is not that position's
 * character, whether it is not written yet or was written over, and the reader stops
 * there without taking it.
 *
 * The tag is one byte, the lap number plus one (so that a slot never written, all zero,
 * is not taken for lap 0's), which makes a slot 16 bits and the ring 32 KiB. It repeats
 * after 256 laps: a slot written 256 laps late would be taken for a current one. That
 * needs a CPU to be held between its add and its store, with interrupts off, while the
 * others write four megabytes of text. */
static uint16_t slots[EXO_CONSOLE_LOG_CHARS];
/* How many characters have been given a position: the low half of the number, which is
 * all a writer needs, since a slot and its tag are the same for positions 2^32 apart. A
 * CPU with registers of 32 bits has no instruction that adds to more at once. */
static uint32_t claimed;
/* The whole number as the reader last saw it. */
static uint64_t end_seen;

static uint16_t lap_tag(uint32_t position) {
    return (uint16_t)((position / EXO_CONSOLE_LOG_CHARS + 1) & 0xFF);
}

static uint32_t claim(void) {
    return __atomic_fetch_add(&claimed, 1, __ATOMIC_RELAXED);
}

static void store(uint32_t position, char c) {
    uint16_t slot = (uint16_t)(lap_tag(position) << 8 | (uint8_t)c);
    __atomic_store_n(&slots[position % EXO_CONSOLE_LOG_CHARS], slot, __ATOMIC_RELEASE);
}

void exo_console_log_put(char c) {
    store(claim(), c);
}

size_t exo_console_log_read(uint64_t *offset, char *out, size_t max) {
    end_seen += __atomic_load_n(&claimed, __ATOMIC_ACQUIRE) - (uint32_t)end_seen;
    uint64_t end = end_seen;
    uint64_t at = *offset < end ? *offset : end;
    if (end - at > EXO_CONSOLE_LOG_CHARS) at = end - EXO_CONSOLE_LOG_CHARS;

    size_t count = 0;
    while (count < max && at < end) {
        uint16_t slot = __atomic_load_n(&slots[at % EXO_CONSOLE_LOG_CHARS], __ATOMIC_ACQUIRE);
        if (slot >> 8 != lap_tag((uint32_t)at)) break;
        out[count++] = (char)slot;
        at++;
    }
    *offset = at;
    return count;
}
