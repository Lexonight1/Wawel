"""The machine the QEMU suites boot: one place for what depends on it.

Which machine is said the way the Makefile is told, by ARCH in the environment: a PC
(x86_64, the default) under qemu-system-x86_64, or the RISC-V virt machine
(ARCH=riscv64). A suite takes from here the emulator's name, the machine's build
directory, how its disk image is put together and the options that boot it, and adds
what only that suite needs. What a suite types reaches the guest as key presses
(the emulator's "sendkey"): a PS/2 keyboard on the PC, a virtio keyboard on RISC-V.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import mkdisk_image  # noqa: E402  (found through the line above)

ARCH = os.environ.get("ARCH", "x86_64")
if ARCH not in ("x86_64", "riscv64"):
    sys.exit(f"ARCH={ARCH}: the suites know x86_64 and riscv64")
PC = ARCH == "x86_64"
QEMU = f"qemu-system-{ARCH}"
BUILD = "build" if PC else f"build/{ARCH}"
IMAGE = f"{BUILD}/os.img"


def built(*names):
    """Files of this machine's build, by name: built("hello.elf", "ns.elf")."""
    return [f"{BUILD}/{name}" for name in names]


def make(*arguments, **options):
    """Run make for this machine."""
    return subprocess.run(["make", f"ARCH={ARCH}", *arguments], check=True, **options)


def make_image(image, filesystem):
    """Put the machine's disk image together around a filesystem image: with the boot
    loader and the kernel on a PC, with the shell alone where the firmware loads the
    kernel."""
    if PC:
        subprocess.run(["python3", "tools/mkboot_image.py", image, filesystem], check=True)
    else:
        subprocess.run(["python3", "tools/mkdisk_image.py", image, filesystem,
                        "--shell", f"{BUILD}/shell_disk.bin"], check=True)


def cpu_options(kvm=False, apic=True):
    """The machine, the accelerator and the CPU model. On a PC under TCG the model gets
    RDRAND added, because the kernel refuses to boot without a hardware random generator;
    `apic=False` gives a CPU without a local APIC, which the kernel runs on one CPU. The
    RISC-V machine runs under TCG only: this host cannot run such a guest under KVM."""
    if not PC:
        if kvm or not apic:
            sys.exit("--kvm and --no-apic are for the PC; the RISC-V machine has neither")
        return ["-machine", "virt"]
    if kvm:
        return ["-enable-kvm", "-cpu", "host"]
    return ["-cpu", "qemu64,+rdrand" if apic else "qemu64,-apic,+rdrand"]


def boot_options(image, snapshot="on", display=True):
    """What boots `image` on the RISC-V machine: the kernel, which the firmware loads,
    told which volume to boot from; the disk; a keyboard to type on; and a display unless
    the suite wants the machine without one. A PC boots from its disk alone and has its
    keyboard and display built in, so a PC suite attaches its own disks."""
    if PC:
        raise RuntimeError("a PC suite attaches its own disks")
    options = ["-kernel", f"{BUILD}/kernel.elf",
               "-append", f"boot_vol={mkdisk_image.read_volume_id(image).hex()}",
               "-global", "virtio-mmio.force-legacy=false",
               "-drive", f"id=boot,if=none,format=raw,file={image},snapshot={snapshot}",
               "-device", "virtio-blk-device,drive=boot",
               "-device", "virtio-keyboard-device"]
    return options + (["-device", "virtio-gpu-device"] if display else [])


def qemu_version():
    """The emulator's version line, for a benchmark log."""
    return subprocess.check_output([QEMU, "--version"], text=True).splitlines()[0]


def user_toolchain():
    """(compiler, flags, linker, libraries) for a Ring-3 program, as the Makefile builds
    them: the libraries are what this machine links into every program."""
    compiler, flags, linker, libraries = make(
        "-s", "--no-print-directory", "print-user-toolchain", stdout=subprocess.PIPE,
        text=True).stdout.split("\n")[:4]
    return compiler, flags.split(), linker, libraries.split()
