"""Broken versions of a capability's ID in shared memory that only two CPUs at once can
show. An ordering that is too weak is not among them: the host's CPU keeps its stores in
order whatever the code asks for, and no plain access hangs on these.

Run it: python3 tests/broken_versions.py tests/broken_versions/shared_cap_races.py"""
TARGET = "test-ring-races"
S = 'adapters/user/sdk/exo_shared_cap.h'
BROKEN = [
    (S, 'the reader does not look at the count again',
     ' || __atomic_load_n(&shared->turn, __ATOMIC_RELAXED) != turn', ''),
    (S, 'the count does not say that the halves are being written',
     '    __atomic_store_n(&shared->turn, turn + 1, __ATOMIC_RELAXED);\n', ''),
    (S, 'the count moves before the halves are there',
     '&shared->turn, turn + 1, __ATOMIC_RELAXED', '&shared->turn, turn + 2, __ATOMIC_RELAXED'),
    (S, 'a half is written with a plain store',
     '    __atomic_store_n(&shared->low, (uint32_t)cap, __ATOMIC_RELEASE);',
     '    shared->low = (uint32_t)cap;'),
    (S, 'a half is read with a plain load',
     '__atomic_load_n(&shared->high, __ATOMIC_ACQUIRE)', 'shared->high'),
]
