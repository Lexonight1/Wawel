/* Where the kernel is loaded and entered. */
ASSERT(0, "blank: the address the firmware or the emulator enters the kernel at")
_kernel_base = 0x200000;
INCLUDE adapters/arch/newcpu_common/kernel.ld
