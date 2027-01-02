# newcpu_size: what is this CPU's own of the build; the rest is in newcpu_common.
ARCH_DIRS = adapters/arch/newcpu_size adapters/arch/newcpu_common adapters/arch/arch_common
ARCH_BITS = newbits
ARCH_SIZE_CFLAGS  = $(error blank: the instruction set and the calling convention of this size)
ARCH_SIZE_LDFLAGS = $(error blank: the linker's -m for this size, and -z max-page-size=4096 if it lays out for larger pages)
ARCH_QEMU = $(error blank: the emulator, qemu-system-...)
ARCH_LINKER_SCRIPT = adapters/arch/newcpu_size/linker.ld
include adapters/arch/newcpu_common/arch.mk
