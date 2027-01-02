# The PC with a CPU in 32-bit mode, for the root Makefile, which includes this file when
# ARCH is x86_32: what is this size's own. The machine is the 64-bit one's, and so is its
# boot loader, which leaves the CPU in protected mode here; the rest is in x86_common.
ARCH_DIRS = adapters/arch/x86_32 adapters/arch/x86_common
ARCH_BITS = 32
include adapters/arch/x86_common/arch.mk

# Code generation, for the kernel and for Ring-3 programs alike: no instruction that
# touches a floating-point register, the x87's included, which a 32-bit compiler uses to
# copy 8 bytes at once.
ARCH_CFLAGS = -m32 -march=i686 -mno-80387 -mno-mmx -mno-sse -mno-sse2 \
              -mstack-protector-guard=global
LD          = ld -m elf_i386

# The functions the compiler calls of its own accord. They are named one by one and not
# found through ARCH_DIRS, because the rest of arch_common is for machines with a device
# tree, and some of its files have the names of this family's.
ARCH_TASK_OBJS    += syscall_block
ARCH_MACHINE_OBJS += compiler_support
include adapters/arch/arch_common/compiler_support.mk

$(BUILD)/compiler_support.o $(BUILD)/compiler_support_32.o: $(BUILD)/%.o: adapters/arch/arch_common/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

# $(call arch_run,<image>): boot it in QEMU with the console on this terminal.
arch_run = qemu-system-i386 -enable-kvm -cpu host -smp 4 -drive format=raw,file=$(1) -serial stdio -no-reboot

ARCH_LINKER_SCRIPT = adapters/arch/x86_common/linker.ld

$(BUILD)/%.o: %.S | $(BUILD)
	$(NASM) -f elf32 -DX86_BITS=32 $< -o $@
