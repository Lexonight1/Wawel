# The RISC-V virt machine (riscv64, entered in supervisor mode by OpenSBI with a device
# tree): its toolchain, what the kernel links from this directory, and how it is run. The
# Makefile at the top of the tree includes this file when ARCH is riscv64; see the PC's
# file of the same name for what each variable is.

CC      = riscv64-linux-gnu-gcc
LD      = riscv64-linux-gnu-ld
OBJCOPY = riscv64-linux-gnu-objcopy

# Code generation, for the kernel and for user programs alike: no floating point, code
# that runs wherever it is linked in the low 2^47 (medany), no use of the gp register
# (nothing sets it), and no unaligned loads or stores.
ARCH_CFLAGS = -march=rv64imac_zicsr_zifencei -mabi=lp64 -mcmodel=medany -mno-relax \
              -msmall-data-limit=0 -mstrict-align -mstack-protector-guard=global

# Kernel sources outside this directory that this machine needs: the device-tree reader
# and the driver for its disk.
ARCH_KERNEL_DIRS  = adapters/devicetree adapters/virtio

ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu serial_console clock tick plic tree_entropy tree_memory_map tree_boot_volume tree_storage tree_devices devices \
                    trap boot_tasks machine_syscall fdt virtio_blk compiler_support virtio_task_queue virtio_task_queue_syscall
ARCH_ASM_OBJS     = entry trap_entry
# The built-in user-mode drivers this machine boots with, from adapters/user/drivers.
ARCH_DRIVER_OBJS  = init_task init_virt uart_driver virtio_kbd_driver virtio_gpu_driver shell_loader console_task
# Linked into every user program: GCC calls memset(), memcpy() and a libgcc routine on
# this target.
ARCH_USER_LIBS    = $(BUILD)/user_compiler_support.o
# Places the kernel where the firmware enters it, 2 MiB into RAM.
ARCH_LINKER_SCRIPT = adapters/arch/riscv64/linker.ld

$(BUILD)/%.o: adapters/arch/riscv64/%.S | $(BUILD)
	$(CC) $(ARCH_CFLAGS) -c $< -o $@

# The firmware loads the kernel's ELF file itself, so there is no boot loader of ours: the
# disk holds the shell and the filesystem, where every disk of this system has them.
ARCH_BOOT_PARTS =
ARCH_IMAGE_TOOL = tools/mkdisk_image.py

# $(call arch_boot_image,<image>,<filesystem image>): assemble the machine's disk.
arch_boot_image = python3 $(ARCH_IMAGE_TOOL) $(1) $(2) --shell $(BUILD)/shell_disk.bin
# $(call arch_run,<image>): boot the kernel in QEMU with that disk and the console on this
# terminal. The kernel is told which volume to boot from; the Makefile's images carry a
# random ID, so read it back from the image's identity sector (16 bytes at 8 in sector 1).
arch_run = qemu-system-riscv64 -machine virt -smp 1 -m 128M -nographic \
           -global virtio-mmio.force-legacy=false -kernel $(BUILD)/kernel.elf \
           -drive file=$(1),format=raw,if=none,id=disk0 -device virtio-blk-device,drive=disk0 \
           -append "boot_vol=$$(od -An -tx1 -j $$((512 + 8)) -N 16 $(1) | tr -d ' \n')"
