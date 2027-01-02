# The RISC-V virt machine, entered in supervisor mode by OpenSBI with a device tree: what
# its CPUs share of the build. The machine's own arch.mk includes this file; see the PC's
# (x86_common) for what each variable is. One toolchain builds both sizes.

CC      = riscv64-linux-gnu-gcc
LD      = riscv64-linux-gnu-ld $(ARCH_SIZE_LDFLAGS)
OBJCOPY = riscv64-linux-gnu-objcopy

# Code generation, for the kernel and for user programs alike: no floating point, code
# that runs wherever it is linked in the low 2^47 (medany), no use of the gp register
# (nothing sets it), and no unaligned loads or stores.
ARCH_CFLAGS = $(ARCH_SIZE_CFLAGS) -mcmodel=medany -mno-relax \
              -msmall-data-limit=0 -mstrict-align -mstack-protector-guard=global

ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu serial_console clock timer plic $(VIRT_BOOT_OBJS) \
                    exception $(VIRT_OBJS) fpu
ARCH_ASM_OBJS     = boot_entry trap_entry
# The built-in user-mode drivers this machine boots with, from adapters/user/drivers.
ARCH_DRIVER_OBJS  = init_task init_virt uart_driver $(VIRT_DRIVERS)
# 128 MiB is enough, and the firmware needs no CPU named.
ARCH_MACHINE = -machine virt -m 128M

include adapters/arch/arch_common/virt.mk
