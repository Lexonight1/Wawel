"""What the benchmark tools do about the host they run on.

Under KVM a guest counts host cycles, so a boot whose virtual CPU sat on a slower host
core measures everything slower, whatever the kernel did. Two guards, shared by the
syscall microbenchmark and the disk benchmarks:

  * the runner keeps itself, and so QEMU, off the host's efficiency cores;
  * every boot carries a reading of the host's speed, timed by the guest with no kernel
    code in it (`empty` in tests/ipc_bench_app.c, bench_host_cycles() in
    tests/bench_common.h), and a boot whose reading is more than SLOW_HOST times the
    fastest one in the comparison is reported and left out."""
import os

# Linux lists the performance cores here on a CPU that also has efficiency cores.
FAST_HOST_CPUS = "/sys/devices/cpu_core/cpus"
SLOW_HOST = 1.05
MIN_BOOTS = 3


def confine_to_fast_cores():
    """Keep this process, and so QEMU, off the host's efficiency cores if it has any.

    A virtual CPU that lands on an efficiency core measures every operation 17% to 22%
    slower for the whole boot (measured 2026-12-22 on an i9-12900K). An affinity the
    caller has already set is respected: only efficiency cores are taken out of it, and
    if that would leave nothing it is left alone. Returns the host CPUs in use."""
    try:
        with open(FAST_HOST_CPUS, encoding="utf-8") as source:
            listed = source.read().strip()
    except FileNotFoundError:
        return sorted(os.sched_getaffinity(0))
    fast = set()
    for part in listed.split(","):
        first, _, last = part.partition("-")
        fast.update(range(int(first), int(last or first) + 1))
    allowed = os.sched_getaffinity(0) & fast
    if allowed:
        os.sched_setaffinity(0, allowed)
    return sorted(os.sched_getaffinity(0))


def at_full_speed(sides, reading, label=""):
    """Leave out the boots whose host CPU was slow.

    `sides` maps a name to its boots and `reading(boot)` is a boot's host-speed reading in
    cycles. The limit is SLOW_HOST times the lowest reading on any side, so the sides are
    held to one standard. Returns {name: the boots kept, in order} and prints one line,
    starting with `label`, for each side that lost any."""
    limit = min(reading(boot) for side in sides.values() for boot in side) * SLOW_HOST
    kept = {name: [boot for boot in side if reading(boot) <= limit]
            for name, side in sides.items()}
    for name, side in sides.items():
        if len(kept[name]) < len(side):
            print(f"{label}{name}: left out {len(side) - len(kept[name])} of {len(side)} boots, "
                  f"host CPU slow (reading above {limit:.0f} cycles)")
    return kept


def require_boots(kept, label=""):
    """A comparison needs MIN_BOOTS boots at full speed on every side."""
    for name, side in kept.items():
        if len(side) < MIN_BOOTS:
            raise ValueError(f"{label}{name}: only {len(side)} boot(s) on a host CPU at full "
                             f"speed; at least {MIN_BOOTS} are needed")
