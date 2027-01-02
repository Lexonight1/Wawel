# The PC with a 64-bit CPU, for the root Makefile, which includes this file when ARCH is
# x86_64. What a machine's file says: its folders, where a file is looked for in this
# order; code generation; the linker script; and how the machine is run. What the CPUs of
# a family share is in the family's arch.mk.
ARCH_DIRS = adapters/arch/x86_64 adapters/arch/x86_common
include adapters/arch/x86_common/arch.mk

# Code generation, for the kernel and for Ring-3 programs alike.
ARCH_CFLAGS = -m64 -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mcmodel=small \
              -mstack-protector-guard=global
# Places the kernel at 1 MiB and the built-in drivers' code where tasks can run it.
ARCH_LINKER_SCRIPT = adapters/arch/x86_common/linker.ld

$(BUILD)/%.o: %.S | $(BUILD)
	$(NASM) -f elf64 -DX86_BITS=64 $< -o $@

# $(call arch_run,<image>): boot it in QEMU with the console on this terminal.
arch_run = qemu-system-x86_64 -enable-kvm -cpu host -smp 4 -drive format=raw,file=$(1) -serial stdio -no-reboot
