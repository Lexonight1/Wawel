#!/usr/bin/env bash
# The full regression: every host test target, the C host tests again under the
# sanitizers, each fuzz target for a minute, each host test against broken copies of the
# code it tests, the QEMU suites on the normal build and on each test-flag build, the
# RISC-V machine's suite and the PC's suites again on that machine, the same for the ARM
# machine, and three boot loops (460 boots). About 48 minutes, 15 of them the broken copies.
#
#   tests/regression.sh [log-directory] [part ...]   (default: build/regression, every part)
#
# The parts are host, broken, riscv, pc, arm, boots and final, and they need nothing of
# one another but the tree they run in: in a copy of the tree each (git worktree), they
# can run at the same time. LISTS='[a-e]*' gives the part broken those lists only.
#
# One PASS or FAIL line per step, a summary, and a non-zero exit status if anything
# failed. Each step's output is in <log-directory>/<step>.log. Run it at a milestone;
# in between, run only the tests a change affects.
# It rebuilds build/ several times with test flags and leaves the normal build in place.
#
# It needs KVM, and nothing else using build/ while it runs.
set -u
cd "$(dirname "$0")/.."

# An option is not a log directory: print the text above and run nothing.
case "${1:-}" in -*) sed -n '2,19p' "$0"; exit 2 ;; esac
LOGS=${1:-build/regression}
[ $# -eq 0 ] || shift
PARTS=${*:-host broken riscv pc arm boots final}
for part in $PARTS; do
    case $part in host|broken|riscv|pc|arm|boots|final) ;; *) echo "no such part: $part"; exit 2 ;; esac
done
mkdir -p "$LOGS" || exit 2
ROUTER="python3 tests/fs_router_qemu.py"
steps=0
failed=0

# report <PASS|FAIL> <seconds> <step> <detail>
report() {
    steps=$((steps + 1))
    [ "$1" = PASS ] || failed=$((failed + 1))
    printf '%-5s %4ss  %-18s %s\n' "$1" "$2" "$3" "$4"
}

# run <step> <command...>: a step passes when its command exits 0 within 400 seconds
# (STEP_SECONDS, for a step that is known to take longer).
run() {
    local step=$1 start=$SECONDS
    shift
    if timeout "${STEP_SECONDS:-400}" "$@" > "$LOGS/$step.log" 2>&1; then
        report PASS $((SECONDS - start)) "$step" "$(tail -1 "$LOGS/$step.log" | cut -c1-70)"
    else
        report FAIL $((SECONDS - start)) "$step" "$(tail -1 "$LOGS/$step.log" | cut -c1-70)"
    fi
}

# build [flags]: the image with EXTRA_CFLAGS=<flags>; no flags is the normal build.
build() {
    local start=$SECONDS
    if make "EXTRA_CFLAGS=${1:-}" > "$LOGS/build.log" 2>&1; then
        echo "## build: ${1:-normal}"
    else
        report FAIL $((SECONDS - start)) "build" "${1:-normal}: see $LOGS/build.log"
    fi
}

part_host() {
echo "## host tests"
build
for target in $(grep -o '^test-[a-z0-9-]*' Makefile); do
    run "$target" make -j1 "$target"
done

# The targets that build a C program, with AddressSanitizer and UndefinedBehaviorSanitizer.
echo "## host tests under the sanitizers"
for target in $(awk -F: '/^test-[a-z0-9-]*:/ {t=$1} /^\t.*call host_test/ {print t}' Makefile | uniq); do
    run "san-${target#test-}" make -j1 "$target" SANITIZE=1
done

# The same as programs of 32 bits, the width of a 32-bit machine; not the ones that test
# the code of the 64-bit PC itself. The host needs the 32-bit C library.
echo "## host tests in 32 bits"
for target in $(awk -F: '/^test-[a-z0-9-]*:/ {t=$1} /^\t.*call host_test/ {print t}' Makefile | uniq); do
    [[ $target = test-x86-* ]] || run "b32-${target#test-}" make -j1 "$target" BITS=32
done

# A report here is a fault in the kernel's code or in the fuzz target, never a flake:
# the input that caused it is in build/fuzz/<name>/.
echo "## fuzzing"
for target in $(grep -o '^fuzz-[a-z0-9-]*' Makefile); do
    run "$target" make -j1 "$target"
done
run "fuzz-spawn-32" make -j1 fuzz-spawn BITS=32

}

part_broken() {
# Each host test against broken copies of the code it tests (tests/broken_versions.py):
# a list goes out of date without a word when the code moves under it, or when a later
# change takes away what a test's case stood on, and only running it again shows that.
echo "## the tests against broken versions of their code"
for list in tests/broken_versions/${LISTS:-*}.py; do
    STEP_SECONDS=900 run "broken-$(basename "$list" .py)" python3 tests/broken_versions.py "$list"
done

}

# The suites below, on another machine: ARCH names the machine to them as it does to make
# (tests/qemu_board.py). All under TCG: this host cannot run such a guest under KVM.
# on <arch> <step> <command...>
on() {
    local arch=$1 step=$2
    shift 2
    ARCH=$arch run "$step" "$@"
}
# build_for <arch> [flags]: that machine's system with EXTRA_CFLAGS=<flags>; no flags is
# the normal build.
build_for() {
    local arch=$1 start=$SECONDS
    if make "ARCH=$arch" "EXTRA_CFLAGS=${2:-}" > "$LOGS/build.log" 2>&1; then
        echo "## $arch build: ${2:-normal}"
    else
        report FAIL $((SECONDS - start)) "build_$arch" "${2:-normal}: see $LOGS/build.log"
    fi
}
rv() { on riscv_64 "$@"; }
rv_build() { build_for riscv_64 "${1:-}"; }
arm() { on arm_64 "$@"; }
arm_build() { build_for arm_64 "${1:-}"; }

part_riscv() {
# The RISC-V kernel is built in a directory of its own and does not disturb the PC's.
echo "## RISC-V"
rv_build
run riscv_boot       python3 tests/riscv_boot_qemu.py
echo "## the suites on RISC-V"
rv rv_router_1       $ROUTER --cpus 1 --normal-build
rv rv_router_4       $ROUTER --cpus 4 --normal-build
rv rv_no_display     $ROUTER --cpus 4 --normal-build --no-display
rv rv_user_fault_1   python3 tests/user_fault_qemu.py --cpus 1
rv rv_user_fault_4   python3 tests/user_fault_qemu.py --cpus 4
rv rv_srv_attack_1   python3 tests/server_attack_qemu.py --cpus 1
rv rv_srv_attack_4   python3 tests/server_attack_qemu.py --cpus 4
rv rv_exhaust_1      python3 tests/exhaust_qemu.py --cpus 1
rv rv_exhaust_4      python3 tests/exhaust_qemu.py --cpus 4
rv rv_time_slice_1   python3 tests/time_slice_qemu.py --cpus 1
rv rv_fpu_1          python3 tests/fpu_qemu.py --cpus 1
rv rv_large_1        python3 tests/large_qemu.py --cpus 1
rv rv_time_slice_4   python3 tests/time_slice_qemu.py --cpus 4
rv rv_fpu_4          python3 tests/fpu_qemu.py --cpus 4
rv rv_large_4        python3 tests/large_qemu.py --cpus 4
rv rv_pool_1         python3 tests/fs_pool_qemu.py --cpus 1
rv rv_pool_4         python3 tests/fs_pool_qemu.py --cpus 4
rv rv_sharded_1      python3 tests/exofs_sharded_qemu.py --cpus 1
rv rv_sharded_4      python3 tests/exofs_sharded_qemu.py --cpus 4
rv rv_sync_ipc_1     python3 tests/sync_ipc_qemu.py --cpus 1
rv rv_sync_ipc_4     python3 tests/sync_ipc_qemu.py --cpus 4
rv rv_notify         python3 tests/notification_qemu.py --cpus 4
rv rv_ipc_sender     python3 tests/ipc_sender_qemu.py --cpus 4
rv rv_idle_1         python3 tests/idle_qemu.py --cpus 1
rv rv_idle_4         python3 tests/idle_qemu.py --cpus 4
rv rv_console_switch_1 python3 tests/console_switch_qemu.py --cpus 1
rv rv_console_switch_4 python3 tests/console_switch_qemu.py --cpus 4
# RAM reached through an alias only: a physical address taken for a pointer faults.
rv_build -DEXO_RAM_ALIAS_TEST
rv rv_alias_router   $ROUTER --cpus 4 --normal-build
rv rv_alias_fault    python3 tests/user_fault_qemu.py --cpus 4
rv rv_alias_pool     python3 tests/fs_pool_qemu.py --cpus 4
rv rv_alias_sharded  python3 tests/exofs_sharded_qemu.py --cpus 4
rv rv_alias_sync_ipc python3 tests/sync_ipc_qemu.py --cpus 1
rv rv_alias_notify   python3 tests/notification_qemu.py --cpus 4
rv_build -DEXO_FS_CRASH_TEST
rv rv_crash_1        python3 tests/fs_crash_qemu.py --cpus 1
rv rv_crash_4        python3 tests/fs_crash_qemu.py --cpus 4
rv_build -DEXO_PRIVACY_TEST
rv rv_privacy_1      python3 tests/ipc_sender_qemu.py --privacy --cpus 1
rv rv_privacy_4      python3 tests/ipc_sender_qemu.py --privacy --cpus 4
rv_build -DEXO_TRACE
rv rv_trace_1        python3 tests/trace_qemu.py --cpus 1
rv rv_trace_4        python3 tests/trace_qemu.py --cpus 4
rv_build -DEXO_QUEUE_ATTACK_TEST
rv rv_queue_attack_1 python3 tests/queue_attack_qemu.py --cpus 1
rv rv_queue_attack_4 python3 tests/queue_attack_qemu.py --cpus 4
rv_build -DEXO_CONSOLE_LOG_TEST
rv rv_console_log_1  python3 tests/console_log_qemu.py --cpus 1
rv rv_console_log_4  python3 tests/console_log_qemu.py --cpus 4
rv_build -DEXO_DRIVER_RESTART_TEST=1
rv rv_restart_1      python3 tests/driver_restart_qemu.py --cpus 1
rv rv_restart_4      python3 tests/driver_restart_qemu.py --cpus 4
rv_build -DEXO_DRIVER_RESTART_TEST=2
rv rv_restart_left   python3 tests/driver_restart_qemu.py --cpus 4
rv_build
}

part_pc() {
echo "## the PC"
build
run idle_kvm_ahci    python3 tests/idle_qemu.py --cpus 4 --kvm --ahci --max-wakeups 5
run idle_kvm_ide     python3 tests/idle_qemu.py --cpus 4 --kvm --max-wakeups 5
run idle_kvm_2cpu    python3 tests/idle_qemu.py --cpus 2 --kvm --max-wakeups 5
run idle_tcg_4       python3 tests/idle_qemu.py --cpus 4
run idle_tcg_1       python3 tests/idle_qemu.py --cpus 1
run shell_exit       python3 tests/shell_exit_qemu.py
# The consoles on one display: F12 shows the console log, F10 the shell again.
run console_switch_kvm python3 tests/console_switch_qemu.py --cpus 4 --kvm
run console_switch_tcg python3 tests/console_switch_qemu.py --cpus 4
run console_switch_1   python3 tests/console_switch_qemu.py --cpus 1 --no-apic
run ide_1cpu         $ROUTER --cpus 1 --no-apic --normal-build
run ide_4cpu         $ROUTER --cpus 4 --normal-build
run ide_4cpu_kvm     $ROUTER --cpus 4 --normal-build --kvm
run ahci_polled      $ROUTER --cpus 1 --no-apic --normal-build --ahci
run ahci_ncq         $ROUTER --cpus 4 --normal-build --ahci --ahci-irq
run ahci_ncq_kvm     $ROUTER --cpus 4 --normal-build --ahci --ahci-irq --kvm
run pool_ide         python3 tests/fs_pool_qemu.py --cpus 4
run pool_1cpu        python3 tests/fs_pool_qemu.py --cpus 1 --no-apic
run pool_ncq         python3 tests/fs_pool_qemu.py --cpus 4 --ahci --ahci-irq
run sharded_1cpu     python3 tests/exofs_sharded_qemu.py --cpus 1 --no-apic
run sharded_ncq      python3 tests/exofs_sharded_qemu.py --cpus 4 --ahci --ahci-irq --ide-scratch
run sharded_kvm      python3 tests/exofs_sharded_qemu.py --cpus 4 --ahci --ahci-irq --ide-scratch --kvm
run format_ide       python3 tests/exofs_format_qemu.py --cpus 1 --no-apic
run format_kvm       python3 tests/exofs_format_qemu.py --cpus 4 --kvm
run write_error      $ROUTER --cpus 4 --normal-build --ahci --ahci-irq --ahci-write-error
run sync_ipc_4       python3 tests/sync_ipc_qemu.py --cpus 4
run sync_ipc_1       python3 tests/sync_ipc_qemu.py --cpus 1 --no-apic
run notify           python3 tests/notification_qemu.py --cpus 4
run ipc_sender       python3 tests/ipc_sender_qemu.py --cpus 4
run kernel_probe     python3 tests/ahci_kernel_probe_qemu.py --cpus 1
run boot_select      python3 tests/boot_select_qemu.py --cpus 1
run ack_timeout_kvm  python3 tests/ack_timeout_qemu.py --cpus 4 --kvm
run ack_timeout_tcg  python3 tests/ack_timeout_qemu.py --cpus 1
run user_fault_kvm   python3 tests/user_fault_qemu.py --cpus 4 --kvm
run user_fault_tcg   python3 tests/user_fault_qemu.py --cpus 1 --no-apic
run srv_attack_kvm   python3 tests/server_attack_qemu.py --cpus 4 --kvm
run srv_attack_tcg   python3 tests/server_attack_qemu.py --cpus 1 --no-apic
run exhaust_kvm      python3 tests/exhaust_qemu.py --cpus 4 --kvm
run exhaust_tcg      python3 tests/exhaust_qemu.py --cpus 1 --no-apic
run time_slice_kvm   python3 tests/time_slice_qemu.py --cpus 4 --kvm
run time_slice_tcg   python3 tests/time_slice_qemu.py --cpus 1 --no-apic
run time_slice_tcg4  python3 tests/time_slice_qemu.py --cpus 4
run fpu_kvm          python3 tests/fpu_qemu.py --cpus 4 --kvm
run large_kvm        python3 tests/large_qemu.py --cpus 4 --kvm
run fpu_tcg          python3 tests/fpu_qemu.py --cpus 1 --no-apic
run large_tcg        python3 tests/large_qemu.py --cpus 1 --no-apic
run fpu_tcg4         python3 tests/fpu_qemu.py --cpus 4
run large_tcg4       python3 tests/large_qemu.py --cpus 4
# These three build with their own test flag and restore the normal build.
run kernel_fault     python3 tests/kernel_fault_qemu.py --cpus 4
run clock_kvm        python3 tests/clock_qemu.py --cpus 4 --kvm
run clock_tcg        python3 tests/clock_qemu.py --cpus 1
run ring3_probe      python3 tests/ahci_probe_qemu.py --cpus 1

build -DEXO_FS_ASYNC_PIPELINE_TEST
run async_pipeline   python3 tests/fs_pool_qemu.py --cpus 4 --ahci --ahci-irq --fs-async-test
build -DEXO_AHCI_NO_NCQ
run sharded_no_ncq   python3 tests/exofs_sharded_qemu.py --cpus 4 --ahci --ahci-irq --ahci-no-ncq --ide-scratch
build -DEXO_AHCI_MSI_TEST
run ahci_msi         python3 tests/ahci_kernel_probe_qemu.py --cpus 4 --msi-test
build -DEXO_AHCI_STAGING_TEST
run ahci_staging     $ROUTER --normal-build --cpus 4 --kvm --ahci --ahci-irq --ahci-staging-test
build -DEXO_FS_CRASH_TEST
run crash_kvm        python3 tests/fs_crash_qemu.py --cpus 4 --kvm
run crash_1cpu       python3 tests/fs_crash_qemu.py --cpus 1 --no-apic
build -DEXO_PRIVACY_TEST
run privacy          python3 tests/ipc_sender_qemu.py --privacy --cpus 1 --no-apic
# Every capability ID above 32 bits: a path that truncates one fails at once.
build -DEXO_CAP_FIRST_GENERATION=0x10000000000ULL
run high_ids_router  $ROUTER --cpus 4 --normal-build --ahci --ahci-irq --kvm
run high_ids_idle    python3 tests/idle_qemu.py --cpus 4 --kvm --max-wakeups 5
build -DEXO_MAILBOX_TEST
run core_mailbox     $ROUTER --cpus 4 --normal-build --boot-only --mailbox-test
# The boot code hands over no display: the shell must come up on the console alone.
# The flight recorder: what it records must be a possible history on every machine.
build -DEXO_TRACE
run trace_kvm        python3 tests/trace_qemu.py --cpus 4 --kvm
run trace_tcg        python3 tests/trace_qemu.py --cpus 1 --no-apic
# The console log: what root reads back is what the console was given, on every machine.
build -DEXO_CONSOLE_LOG_TEST
run console_log_kvm  python3 tests/console_log_qemu.py --cpus 4 --kvm
run console_log_tcg  python3 tests/console_log_qemu.py --cpus 1 --no-apic
# A driver that ends is started again, as often as the first task keeps time for.
build -DEXO_DRIVER_RESTART_TEST=1
run restart_kvm      python3 tests/driver_restart_qemu.py --cpus 4 --kvm
run restart_tcg      python3 tests/driver_restart_qemu.py --cpus 1 --no-apic
build -DEXO_DRIVER_RESTART_TEST=2
run restart_left     python3 tests/driver_restart_qemu.py --cpus 4 --kvm
build -DEXO_NO_DISPLAY_TEST
run no_display_kvm   $ROUTER --cpus 4 --normal-build --no-display --ahci --ahci-irq --kvm
run no_display_tcg   $ROUTER --cpus 1 --no-apic --normal-build --no-display
build
}

part_arm() {
# The ARM system, in a build directory of its own too: its own suite, then the PC's suites
# on it as on the RISC-V machine, typed on a virtio keyboard with the display attached.
echo "## ARM"
arm_build
run arm64_boot     python3 tests/arm64_boot_qemu.py
echo "## the suites on ARM"
arm arm_router_1     $ROUTER --cpus 1 --normal-build
arm arm_router_4     $ROUTER --cpus 4 --normal-build
arm arm_no_display   $ROUTER --cpus 4 --normal-build --no-display
arm arm_user_fault_1 python3 tests/user_fault_qemu.py --cpus 1
arm arm_user_fault_4 python3 tests/user_fault_qemu.py --cpus 4
arm arm_srv_attack_1 python3 tests/server_attack_qemu.py --cpus 1
arm arm_srv_attack_4 python3 tests/server_attack_qemu.py --cpus 4
arm arm_exhaust_1    python3 tests/exhaust_qemu.py --cpus 1
arm arm_exhaust_4    python3 tests/exhaust_qemu.py --cpus 4
arm arm_time_slice_1 python3 tests/time_slice_qemu.py --cpus 1
arm arm_fpu_1        python3 tests/fpu_qemu.py --cpus 1
arm arm_large_1      python3 tests/large_qemu.py --cpus 1
arm arm_time_slice_4 python3 tests/time_slice_qemu.py --cpus 4
arm arm_fpu_4        python3 tests/fpu_qemu.py --cpus 4
arm arm_large_4      python3 tests/large_qemu.py --cpus 4
arm arm_pool_1       python3 tests/fs_pool_qemu.py --cpus 1
arm arm_pool_4       python3 tests/fs_pool_qemu.py --cpus 4
arm arm_sharded_1    python3 tests/exofs_sharded_qemu.py --cpus 1
arm arm_sharded_4    python3 tests/exofs_sharded_qemu.py --cpus 4
arm arm_sync_ipc_1   python3 tests/sync_ipc_qemu.py --cpus 1
arm arm_sync_ipc_4   python3 tests/sync_ipc_qemu.py --cpus 4
arm arm_notify       python3 tests/notification_qemu.py --cpus 4
arm arm_ipc_sender   python3 tests/ipc_sender_qemu.py --cpus 4
arm arm_idle_1       python3 tests/idle_qemu.py --cpus 1
arm arm_idle_4       python3 tests/idle_qemu.py --cpus 4
arm arm_console_switch_1 python3 tests/console_switch_qemu.py --cpus 1
arm arm_console_switch_4 python3 tests/console_switch_qemu.py --cpus 4
arm_build -DEXO_FS_CRASH_TEST
arm arm_crash_1      python3 tests/fs_crash_qemu.py --cpus 1
arm arm_crash_4      python3 tests/fs_crash_qemu.py --cpus 4
arm_build -DEXO_PRIVACY_TEST
arm arm_privacy_1    python3 tests/ipc_sender_qemu.py --privacy --cpus 1
arm arm_privacy_4    python3 tests/ipc_sender_qemu.py --privacy --cpus 4
arm_build -DEXO_TRACE
arm arm_trace_1      python3 tests/trace_qemu.py --cpus 1
arm arm_trace_4      python3 tests/trace_qemu.py --cpus 4
arm_build -DEXO_QUEUE_ATTACK_TEST
arm arm_queue_attack_1 python3 tests/queue_attack_qemu.py --cpus 1
arm arm_queue_attack_4 python3 tests/queue_attack_qemu.py --cpus 4
arm_build -DEXO_CONSOLE_LOG_TEST
arm arm_console_log_1 python3 tests/console_log_qemu.py --cpus 1
arm arm_console_log_4 python3 tests/console_log_qemu.py --cpus 4
arm_build -DEXO_DRIVER_RESTART_TEST=1
arm arm_restart_1    python3 tests/driver_restart_qemu.py --cpus 1
arm arm_restart_4    python3 tests/driver_restart_qemu.py --cpus 4
arm_build -DEXO_DRIVER_RESTART_TEST=2
arm arm_restart_left python3 tests/driver_restart_qemu.py --cpus 4
arm_build
}

part_boots() {
echo "## boot loops"
run boots_ahci_kvm   python3 tests/boot_loop_qemu.py 300 --ahci --ahci-irq --kvm
run boots_ide_kvm    python3 tests/boot_loop_qemu.py 100 --kvm
run boots_ahci_tcg   python3 tests/boot_loop_qemu.py 60 --ahci --ahci-irq
build
}

part_final() {
echo "## the normal build"
build
rv_build
arm_build
# A normal kernel has nothing of the flight recorder in it: not a function, not a byte of
# its ring. A hook that was not compiled out would show here as a symbol.
if readelf -sW build/kernel.elf build/riscv_64/kernel.elf build/arm_64/kernel.elf | grep -q 'exo_trace\| ring$'; then
    report FAIL 0 trace_off "a normal kernel holds a symbol of the flight recorder"
else
    report PASS 0 trace_off "no kernel of a normal build holds anything of the flight recorder"
fi
if grep -q -- '-DEXO_' build/.cflags build/riscv_64/.cflags build/arm_64/.cflags; then
    report FAIL 0 normal_build "a .cflags under build/ still has a test flag"
else
    report PASS 0 normal_build "restored, no test flag in any of the three build directories"
fi

}

for part in $PARTS; do "part_$part"; done

echo "## $((steps - failed)) of $steps steps passed; logs in $LOGS"
[ "$failed" -eq 0 ]
