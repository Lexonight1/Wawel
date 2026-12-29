# The PC (x86_64, booted by a BIOS): its toolchain, what the kernel links from this
# directory, and how its bootable disk image is made and run. The Makefile at the top of
# the tree includes this file when ARCH is x86_64. Another architecture supplies a file of
# the same name that defines the same variables and functions.

CC      = gcc
LD      = ld
OBJCOPY = objcopy
NASM    = nasm

# Code generation, for the kernel and for Ring-3 programs alike.
ARCH_CFLAGS = -m64 -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mcmodel=small \
              -mstack-protector-guard=global

# This directory's kernel objects. They are linked in two places, where they always were:
# ARCH_TASK_OBJS after core's memory code, ARCH_MACHINE_OBJS after the syscall layer. The
# split has no meaning beyond keeping the kernel binary byte for byte what it was.
ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu gdt idt pic pit tsc serial init memory_map boot_volume boot_tasks devices \
                    machine_syscall acpi smp ata_pio pci ahci ahci_dma
ARCH_ASM_OBJS     = trap ap_trampoline
# The built-in Ring-3 drivers this machine boots with, from adapters/user/drivers.
ARCH_DRIVER_OBJS  = init_task init_pc kbd_driver shell_loader ahci_probe console_task
# Places the kernel at 1 MiB and the built-in drivers' code where tasks can run it.
ARCH_LINKER_SCRIPT = adapters/arch/x86_64/linker.ld

$(BUILD)/%.o: adapters/arch/x86_64/%.S | $(BUILD)
	$(NASM) -f elf64 $< -o $@

# The boot loader, and the disk image a BIOS boots: Stage 1, Stage 2, the kernel, the shell
# and the filesystem at the fixed sectors of ports/outbound/exo_config.h.
ARCH_BOOT_PARTS = $(BUILD)/stage1.bin $(BUILD)/stage2.bin
ARCH_IMAGE_TOOL = tools/mkboot_image.py

$(BUILD)/stage1.bin: adapters/boot/stage1.asm adapters/boot/boot.inc adapters/boot/bios_io.inc | $(BUILD)
	$(NASM) -f bin -Iadapters/boot/ $< -o $@

$(BUILD)/stage2.bin: adapters/boot/stage2.asm adapters/boot/boot.inc adapters/boot/bios_io.inc | $(BUILD)
	$(NASM) -f bin -Iadapters/boot/ $< -o $@

# $(call arch_boot_image,<image>,<filesystem image>): assemble a bootable disk image.
arch_boot_image = python3 $(ARCH_IMAGE_TOOL) $(1) $(2)
# $(call arch_run,<image>): boot it in QEMU with the console on this terminal.
arch_run = qemu-system-x86_64 -enable-kvm -cpu host -smp 4 -drive format=raw,file=$(1) -serial stdio -no-reboot
