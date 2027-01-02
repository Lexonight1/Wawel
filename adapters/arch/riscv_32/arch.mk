# 32-bit RISC-V: what is this CPU's own; the rest is in riscv_common.
ARCH_DIRS = adapters/arch/riscv_32 adapters/arch/riscv_common adapters/arch/arch_common
ARCH_SIZE_CFLAGS  = -march=rv32imac_zicsr_zifencei -mabi=ilp32
ARCH_SIZE_LDFLAGS = -m elf32lriscv
ARCH_BITS = 32
ARCH_QEMU = qemu-system-riscv32
ARCH_LINKER_SCRIPT = adapters/arch/riscv_32/linker.ld
include adapters/arch/riscv_common/arch.mk
