/* The console log (core/console/console_log.c): what it keeps, what it lets go of and
 * how a reader learns of it, and what a reader does at a character that a CPU has been
 * given a position for and has not written. The two steps of a write are called apart
 * here to stand in that moment; tests/ring_race_test.c runs writers and a reader on
 * threads. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../core/console/console_log.c"

enum { CHARS = EXO_CONSOLE_LOG_CHARS };

static void reset(uint64_t position) {
    memset(slots, 0, sizeof(slots));
    claimed = (uint32_t)position;
    end_seen = position;
}

/* The character this test writes at a position: every position's differs from the one
 * a lap before it, and all 256 values come up. */
static char char_at(uint64_t position) {
    return (char)(position * 7 + position / CHARS);
}

static void put_through(uint64_t end) {
    uint64_t at = end_seen + (uint32_t)(claimed - (uint32_t)end_seen);
    for (; at < end; at++) exo_console_log_put(char_at(at));
}

/* Read from `from`, at most `max`; require `count` characters, each its position's, and
 * the reader left at `after`. */
static void expect_read(uint64_t from, size_t max, size_t count, uint64_t after) {
    static char out[CHARS + 2];
    assert(max <= CHARS);
    memset(out, 0x55, sizeof(out));
    uint64_t offset = from;
    size_t got = exo_console_log_read(&offset, out + 1, max);
    assert(got == count);
    assert(offset == after);
    for (size_t i = 0; i < got; i++) assert(out[1 + i] == char_at(after - got + i));
    /* Nothing outside what was asked for. */
    assert(out[0] == 0x55 && out[1 + got] == 0x55);
}

static void test_empty(void) {
    reset(0);
    expect_read(0, 16, 0, 0);
    expect_read(UINT64_MAX, 16, 0, 0);
}

static void test_reads_what_was_written(void) {
    reset(0);
    put_through(5);
    expect_read(0, 16, 5, 5);
    expect_read(5, 16, 0, 5);
    /* In pieces. */
    expect_read(0, 2, 2, 2);
    expect_read(2, 2, 2, 4);
    expect_read(4, 2, 1, 5);
    expect_read(0, 0, 0, 0);
    /* A position beyond the end is the end: how a reader asks where the end is. */
    expect_read(100, 16, 0, 5);
    expect_read(UINT64_MAX, 16, 0, 5);
}

static void test_every_byte_value(void) {
    reset(0);
    for (int value = 0; value < 256; value++) exo_console_log_put((char)value);
    char out[256];
    uint64_t offset = 0;
    assert(exo_console_log_read(&offset, out, sizeof(out)) == 256 && offset == 256);
    for (int value = 0; value < 256; value++) assert((unsigned char)out[value] == value);
}

static void test_keeps_the_newest(void) {
    reset(0);
    /* Exactly full: nothing is gone. */
    put_through(CHARS);
    expect_read(0, CHARS, CHARS, CHARS);
    /* One more, and the oldest is gone: the reader is moved up to the oldest kept. */
    put_through(CHARS + 1);
    expect_read(0, CHARS, CHARS, CHARS + 1);
    expect_read(1, 3, 3, 4);
    /* Laps later, from wherever the reader was. */
    put_through(5 * CHARS + 123);
    expect_read(0, CHARS, CHARS, 5 * CHARS + 123);
    expect_read(4 * CHARS + 122, 2, 2, 4 * CHARS + 125);
    expect_read(4 * CHARS + 123, CHARS, CHARS, 5 * CHARS + 123);
    expect_read(5 * CHARS + 100, CHARS, 23, 5 * CHARS + 123);
}

static void test_stops_at_a_character_not_yet_written(void) {
    /* On a ring never written: the slot is all zero. */
    reset(0);
    put_through(3);
    uint64_t pending = claim();
    assert(pending == 3);
    put_through(8);
    expect_read(0, 16, 3, 3);
    expect_read(3, 16, 0, 3);
    store(pending, char_at(pending));
    expect_read(3, 16, 5, 8);

    /* A lap later the slot holds a character, the one of the lap before. */
    put_through(CHARS + 3);
    pending = claim();
    put_through(CHARS + 8);
    expect_read(CHARS, 16, 3, CHARS + 3);
    expect_read(CHARS + 3, 16, 0, CHARS + 3);
    store(pending, char_at(pending));
    expect_read(CHARS + 3, 16, 5, CHARS + 8);

    /* The very first character of the boot. */
    reset(0);
    pending = claim();
    expect_read(0, 16, 0, 0);
    store(pending, char_at(pending));
    expect_read(0, 16, 1, 1);
}

static void test_stops_at_a_character_written_over(void) {
    /* A reader that has seen where the end is, and then a writer that is a lap ahead of
     * it: the slot holds a later position's character. */
    reset(0);
    put_through(10);
    store(CHARS + 3, char_at(CHARS + 3));
    expect_read(0, 16, 3, 3);
}

static void test_tags_repeat_after_256_laps(void) {
    /* Across the lap whose tag is 0, and across the one where the tags begin again. The
     * lap before is written first, as it is in a ring that has come this far: a slot
     * never written is all zero, which only in lap 0 is no position's tag. */
    for (uint64_t lap = 255; lap <= 257; lap++) {
        reset((lap - 1) * CHARS - 3);
        put_through(lap * CHARS + 7);
        expect_read(lap * CHARS - 3, 16, 10, lap * CHARS + 7);
        uint64_t pending = claim();
        expect_read(lap * CHARS + 7, 16, 0, lap * CHARS + 7);
        store(pending, char_at(pending));
        expect_read(lap * CHARS + 7, 16, 1, lap * CHARS + 8);
    }
    /* Written through: 258 laps and what is kept is the last one. */
    reset(0);
    put_through(258ull * CHARS + 5);
    expect_read(0, CHARS, CHARS, 258ull * CHARS + 5);
}

/* A writer counts in 32 bits and the reader in 64. Across the position where the writers'
 * count begins again, for a reader that looks often and for one that has not looked for
 * as long as it may. */
static void test_writers_count_begins_again(void) {
    const uint64_t round = 1ull << 32;
    reset(round - 5);
    put_through(round - 2);
    expect_read(round - 5, 16, 3, round - 2);
    put_through(round + 4);
    expect_read(round - 2, 16, 6, round + 4);
    expect_read(round + 4, 16, 0, round + 4);
    uint32_t pending = claim();
    assert(pending == 4);
    expect_read(round + 4, 16, 0, round + 4);
    store(pending, char_at(round + 4));
    expect_read(UINT64_MAX, 16, 0, round + 5);

    /* A reader far behind is moved up to a position before it. */
    reset(round - CHARS);
    put_through(round + 5);
    expect_read(0, CHARS, CHARS, round + 5);

    /* All but one of 2^32 characters since the last look. */
    reset(3 * round + 100);
    end_seen = 2 * round + 101;
    for (uint64_t at = 3 * round + 90; at < 3 * round + 100; at++) store((uint32_t)at, char_at(at));
    expect_read(3 * round + 90, 16, 10, 3 * round + 100);
}

int main(void) {
    test_empty();
    test_reads_what_was_written();
    test_every_byte_value();
    test_keeps_the_newest();
    test_stops_at_a_character_not_yet_written();
    test_stops_at_a_character_written_over();
    test_tags_repeat_after_256_laps();
    test_writers_count_begins_again();
    puts("console log tests passed");
    return 0;
}
