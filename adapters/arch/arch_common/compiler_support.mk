# The functions a compiler calls of its own accord, for a machine whose compiler does
# (memset(), memcpy(), on RISC-V a libgcc routine): linked into the kernel by naming
# compiler_support among the machine's objects, and into every user program here. The
# file that includes this one has said the machine's objects and drivers before.
ARCH_USER_LIBS = $(BUILD)/user_compiler_support.o

$(BUILD)/user_%.o: adapters/arch/arch_common/%.c $(BUILD)/.cflags | $(BUILD)
	$(CC) $(SHELL_CFLAGS) -c $< -o $@

# A CPU with registers of 32 bits (ARCH_BITS = 32) needs more of them, for 64-bit
# arithmetic: in the kernel, in every user program, and a third time in the image of the
# built-in drivers, which may call nothing else in the kernel. There they have names of
# their own, in the drivers' calls and in the copy alike, so that no call can reach the
# kernel's.
ifeq ($(ARCH_BITS),32)
ARCH_MACHINE_OBJS += compiler_support_32
ARCH_DRIVER_OBJS  += driver_support
ARCH_USER_LIBS    += $(BUILD)/user_compiler_support_32.o
ARCH_DRIVER_FINISH = $(OBJCOPY) --redefine-syms=$(BUILD)/driver_support.names $@

# Each function of the kernel's copy, and what it is called among the drivers.
$(BUILD)/driver_support.names: $(BUILD)/compiler_support_32.o
	$(NM) --defined-only $< | awk '$$2 == "T" {print $$3, "driver" $$3}' > $@

$(BUILD)/driver_support.o: adapters/arch/arch_common/compiler_support_32.c | $(BUILD)
	$(CC) $(DRIVER_CFLAGS) -c $< -o $@
	$(ARCH_DRIVER_FINISH)

$(addprefix $(BUILD)/,$(addsuffix .o,$(ARCH_DRIVER_OBJS))): $(BUILD)/driver_support.names
endif
