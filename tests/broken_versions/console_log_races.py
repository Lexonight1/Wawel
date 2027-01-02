"""Broken versions of the console log's ring that only two CPUs at once can show: an
access that is not atomic, and a reader that takes a slot a writer has not reached.

Run it: python3 tests/broken_versions.py tests/broken_versions/console_log_races.py"""
TARGET = "test-ring-races"
RING = 'core/console/console_log.c'
BROKEN = [
    (RING, 'a slot is written with a plain store',
     '    __atomic_store_n(&slots[position % EXO_CONSOLE_LOG_CHARS], slot, __ATOMIC_RELEASE);',
     '    slots[position % EXO_CONSOLE_LOG_CHARS] = slot;'),
    (RING, 'a slot is read with a plain load',
     '        uint16_t slot = __atomic_load_n(&slots[at % EXO_CONSOLE_LOG_CHARS], __ATOMIC_ACQUIRE);',
     '        uint16_t slot = slots[at % EXO_CONSOLE_LOG_CHARS];'),
    (RING, 'two writers can be given one position',
     '    return __atomic_fetch_add(&claimed, 1, __ATOMIC_RELAXED);',
     '    return claimed++;'),
    (RING, 'the end is read with a plain load',
     '    end_seen += __atomic_load_n(&claimed, __ATOMIC_ACQUIRE) - (uint32_t)end_seen;',
     '    end_seen += claimed - (uint32_t)end_seen;'),
    (RING, 'the reader takes a slot whatever its tag',
     '        if (slot >> 8 != lap_tag((uint32_t)at)) break;\n', ''),
]
