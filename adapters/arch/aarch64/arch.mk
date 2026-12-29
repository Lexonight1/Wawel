# The 64-bit ARM machine (QEMU's virt), for the root Makefile: the same variables as
# adapters/arch/x86_64/arch.mk.

CC      = aarch64-linux-gnu-gcc
# This linker lays a program out for pages of 64 KiB unless told otherwise, which pads
# the shell's 23 KiB to 90: the machine's pages are 4 KiB, as on the other machines.
LD      = aarch64-linux-gnu-ld -z max-page-size=4096
OBJCOPY = aarch64-linux-gnu-objcopy

# -mgeneral-regs-only: the kernel saves no floating-point register, so nothing may use
# one, the compiler included. -mstrict-align: no access the compiler makes is unaligned.
# ARMv8.0: what every 64-bit ARM CPU has. The one later instruction the kernel uses, for
# the user-access window, is written by its encoding where it is used.
# -mno-outline-atomics: an atomic operation is the ARMv8.0 instructions, in place. This
# compiler otherwise calls a libgcc routine for each (__aarch64_swp1_acq for the kernel
# lock), which picks a newer instruction at run time, and there is no libgcc here.
ARCH_CFLAGS = -march=armv8-a -mgeneral-regs-only -mstrict-align -mno-outline-atomics \
              -mstack-protector-guard=global

# Kernel sources outside this directory that this machine needs: the device-tree reader
# with what every machine with a device tree takes from it, and the driver for its disk.
ARCH_KERNEL_DIRS  = adapters/devicetree adapters/virtio

ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu pl011_console clock tick gic tree_entropy tree_memory_map tree_boot_volume tree_storage \
                    tree_devices devices trap boot_tasks machine_syscall fdt virtio_blk compiler_support virtio_task_queue virtio_task_queue_syscall
ARCH_ASM_OBJS     = entry trap_entry
# The built-in user-mode drivers this machine boots with, from adapters/user/drivers.
ARCH_DRIVER_OBJS  = init_task init_arm_virt pl011_driver virtio_kbd_driver virtio_gpu_driver shell_loader console_task
# Linked into every user program: the functions GCC calls of its own accord.
ARCH_USER_LIBS    = $(BUILD)/user_compiler_support.o
ARCH_LINKER_SCRIPT = adapters/arch/aarch64/linker.ld

$(BUILD)/%.o: adapters/arch/aarch64/%.S | $(BUILD)
	$(CC) $(ARCH_CFLAGS) -c $< -o $@

# The emulator loads the kernel's ELF file itself, so there is no boot loader of ours: the
# disk holds the shell and the filesystem, where every disk of this system has them.
ARCH_BOOT_PARTS =
ARCH_IMAGE_TOOL = tools/mkdisk_image.py

# $(call arch_boot_image,<image>,<filesystem image>): assemble the machine's disk.
arch_boot_image = python3 $(ARCH_IMAGE_TOOL) $(1) $(2) --shell $(BUILD)/shell_disk.bin
# $(call arch_run,<image>): boot the kernel in QEMU with that disk and the console on this
# terminal. The kernel is told which volume to boot from; the Makefile's images carry a
# random ID, so read it back from the image's identity sector (16 bytes at 8 in sector 1).
arch_run = qemu-system-aarch64 -machine virt -cpu max -smp 1 -m 256M -nographic \
           -global virtio-mmio.force-legacy=false -kernel $(BUILD)/kernel.elf \
           -drive file=$(1),format=raw,if=none,id=disk0 -device virtio-blk-device,drive=disk0 \
           -append "boot_vol=$$(od -An -tx1 -j $$((512 + 8)) -N 16 $(1) | tr -d ' \n')"
