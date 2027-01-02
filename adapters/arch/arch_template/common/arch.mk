# The newcpu machine: what its CPUs share of the build. The machine's own arch.mk includes
# this file.
CC      = $(error blank: the C compiler)
LD      = $(error blank: the linker) $(ARCH_SIZE_LDFLAGS)
OBJCOPY = $(error blank: objcopy, whose name must end so: nm is found by it)

# Code generation, for the kernel and for user programs alike. What every machine has had
# to say, each found the hard way:
#   no floating-point or vector register: the kernel saves none of its own;
#   no small-data or global pointer register, which nothing sets;
#   no unaligned load or store, if the CPU may refuse one;
#   code that reaches the addresses the kernel and the programs are linked at;
#   no calls to a library for what is an instruction (atomic operations).
ARCH_CODE_CFLAGS = $(error blank: those, as this compiler spells them)
ARCH_CFLAGS = $(ARCH_SIZE_CFLAGS) $(ARCH_CODE_CFLAGS) -mstack-protector-guard=global

ARCH_TASK_OBJS    = mmu context
ARCH_MACHINE_OBJS = cpu newuart_console clock timer newchip $(VIRT_BOOT_OBJS) \
                    exception $(VIRT_OBJS) fpu
ARCH_ASM_OBJS     = boot_entry trap_entry
# The built-in user-mode drivers this machine boots with, from adapters/user/drivers; the
# same list is in kernel.ld. These two are for a machine with a 16550 serial port.
ARCH_DRIVER_OBJS  = init_task init_virt uart_driver $(VIRT_DRIVERS)
ARCH_MACHINE = $(error blank: the emulator's machine, its CPU if it needs one named, and its memory)

include adapters/arch/arch_common/virt.mk
