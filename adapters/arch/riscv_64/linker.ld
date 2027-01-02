/* Where OpenSBI loads a supervisor and enters it: 2 MiB into RAM. */
_kernel_base = 0x80200000;
INCLUDE adapters/arch/riscv_common/kernel.ld
