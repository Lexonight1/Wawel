"""Broken versions of the template for a new CPU, and of the kernel around it: what would
leave the template short of something, or with something nobody needs.

The target follows the template's instructions in a copy of the tree and builds what
comes of it (tests/arch_template_test.py).

Run it: python3 tests/broken_versions.py tests/broken_versions/arch_template.py"""
TARGET = "test-arch-template"
SAYS = r"arch template: FAIL"
TEST = "python3 tests/arch_template_test.py"
COMMON = "adapters/arch/arch_template/common/"
SIZE = "adapters/arch/arch_template/size/"
BROKEN = [
    (COMMON + 'context.c', 'a function of the port is not there',
     'void arch_set_kernel_stack(uint64_t kstack_top) {\n    newcpu_this_cpu()->kernel_sp = kstack_top;\n}\n', ''),
    (COMMON + 'mmu.c', 'a function of the port has other arguments',
     'void mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr)', 'void mmu_unmap_page(uint64_t virt_addr)'),
    (COMMON + 'trap_entry.S', 'an entry the scheduler calls is not there',
     '    .globl arch_enter_idle\narch_enter_idle:\n', ''),
    (COMMON + 'arch.mk', 'a file is not built', 'exception $(VIRT_OBJS) fpu', 'exception $(VIRT_OBJS)'),
    (COMMON + 'kernel.ld', "the kernel's end is not said", '    _kernel_end = .;\n', ''),
    (COMMON + 'include/user_abi_arch.h', "a program's class is not said",
     '#define ARCH_ELF_CLASS      (__SIZEOF_POINTER__ / 4)\n', ''),
    (COMMON + 'include/memory_map_arch.h', 'a pointer made without uintptr_t, which only 32 bits refuse',
     'return (void *)(uintptr_t)phys;', 'return (void *)phys;'),
    (SIZE + 'include/size_arch.h', 'a register has 8 bytes in both sizes',
     '#define WORD (newbits / 8)', '#define WORD 8'),
    (SIZE + 'arch.mk', 'the 32-bit machine has no 64-bit arithmetic', 'ARCH_BITS = newbits', 'ARCH_BITS = 64'),
    (COMMON + 'timer.c', 'a blank under a condition no build meets',
     '#error "blank: mask the timer\'s interrupt, or stop the timer"\n',
     '#ifdef EXO_NEVER_DEFINED\n#error "blank: mask the timer\'s interrupt, or stop the timer"\n#endif\n'),
    (COMMON + 'cpu.c', 'a blank written another way',
     '#error "blank: interrupts off"', '#error "interrupts off"'),
    (COMMON + 'cpu.c', 'a function no port asks for',
     'void arch_cpu_halt(void) {', 'void arch_cpu_rest(void) {}\n\nvoid arch_cpu_halt(void) {'),
    (COMMON + 'fpu.c', 'the compiler has something to say besides',
     '    store(&kept[slot]);', '    int of_no_type = &kept[slot] - kept == -1U; (void)of_no_type;\n    store(&kept[slot]);'),
    (COMMON + 'exception.c', 'a test build does not compile',
     'core_mailbox_dispatch();', 'core_mailbox_dispatch_all();'),
    ('ports/outbound/arch_init.h', 'the port gains a function and the kernel calls it',
     'void arch_cpu_init(void);', 'void arch_cpu_init(void);\nvoid arch_new_duty(void);\n#define arch_tick_init(hz) (arch_new_duty(), (arch_tick_init)(hz))'),
    ('core/sched/sched.h', "what the template's trap handler calls has another name",
     'sched_resume_after_irq(', 'sched_resume_after_interrupt('),
    ('tools/new_arch.py', "a placeholder keeps its capitals",
     '.replace(placeholder.upper(), name.upper())', ''),
    ('tools/new_arch.py', 'a CPU that exists is written over',
     '        if os.path.exists(folder):', '        if False:'),
    ('tools/new_arch.py', "a size's folder takes the family's name",
     '("newcpu_size", f"{options.family}_{size}"), ', ''),
]
