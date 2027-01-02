# 64-bit RISC-V: what is this CPU's own; the rest is in riscv_common.
ARCH_DIRS = adapters/arch/riscv_64 adapters/arch/riscv_common adapters/arch/arch_common
ARCH_SIZE_CFLAGS = -march=rv64imac_zicsr_zifencei -mabi=lp64
ARCH_QEMU = qemu-system-riscv64
# Places the kernel where the firmware enters it, 2 MiB into RAM.
ARCH_LINKER_SCRIPT = adapters/arch/riscv_64/linker.ld
include adapters/arch/riscv_common/arch.mk
