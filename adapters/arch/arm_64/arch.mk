# The 64-bit ARM machine (QEMU's virt), for the root Makefile: the same variables as the
# PC's (x86_64, x86_common). Its chips are in arm_common.
ARCH_DIRS = adapters/arch/arm_64 adapters/arch/arm_common adapters/arch/arch_common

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

ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu pl011_console clock timer gic $(VIRT_BOOT_OBJS) \
                    exception $(VIRT_OBJS) fpu
ARCH_ASM_OBJS     = boot_entry trap_entry
# The built-in user-mode drivers this machine boots with, from adapters/user/drivers.
ARCH_DRIVER_OBJS  = init_task init_arm_virt pl011_driver $(VIRT_DRIVERS)
ARCH_LINKER_SCRIPT = adapters/arch/arm_64/linker.ld
ARCH_QEMU    = qemu-system-aarch64
ARCH_MACHINE = -machine virt -cpu max -m 256M

include adapters/arch/arch_common/virt.mk
