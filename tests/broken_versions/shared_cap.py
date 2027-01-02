"""Broken versions of a capability's ID in shared memory that reading it in turn with the
naming shows.

Run it: python3 tests/broken_versions.py tests/broken_versions/shared_cap.py"""
TARGET = "test-console-ring"
S = 'adapters/user/sdk/exo_shared_cap.h'
BROKEN = [
    (S, 'the high half is lost',
     '    return (cap_id_t)high << 32 | low;', '    (void)high;\n    return low;'),
    (S, 'the high half is not written',
     '(uint32_t)(cap >> 32), __ATOMIC_RELEASE);', '0, __ATOMIC_RELEASE);'),
    (S, 'the halves change places',
     '    return (cap_id_t)high << 32 | low;', '    return (cap_id_t)low << 32 | high;'),
    (S, 'an ID is read while it is being written',
     'turn % 2 || ', ''),
    (S, 'the count stays odd',
     '&shared->turn, turn + 2, __ATOMIC_RELEASE', '&shared->turn, turn + 1, __ATOMIC_RELEASE'),
    (S, 'an ID whose low half is 0 is taken for none',
     '    if (turn % 2 ||', '    if (!low || turn % 2 ||'),
    (S, 'the first count is taken for a named ID only after the next',
     '    if (turn % 2 ||', '    if (!turn || turn % 2 ||'),
]
