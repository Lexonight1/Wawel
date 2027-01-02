/* Host test of the 32-bit PC's syscall convention, both halves of it at work on each
 * other: the program's half (user_syscall.h) makes its calls in this very process, the
 * host's kernel is told to hand them back (seccomp), and the signal that brings them has
 * the registers the INT instruction left, which the test puts in a frame for the kernel's
 * half (syscall_frame_arch.h and syscall_block.c). */
#define _GNU_SOURCE
#include <assert.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <ucontext.h>
#include "syscall_frame.h"
#include "test_frame_arch.h"
#include "user_syscall.h"

#define PAGES 16
static uint8_t *const memory = (uint8_t *)0x50000000; /* the task's, at a user address */

/* The user-access window (ports/outbound/user_access.h), whose instructions are the
 * kernel's alone. While the kernel's half works on a call the task's memory cannot be
 * reached but through it, as on a CPU with SMAP. */
#define _PORTS_OUTBOUND_USER_ACCESS_H_
static bool in_kernel;
static unsigned windows;
static void reachable(bool yes) {
    assert(!mprotect(memory, PAGES * 4096, yes ? PROT_READ | PROT_WRITE : PROT_NONE));
}
static void arch_user_access_begin(void) {
    windows++;
    if (in_kernel) reachable(true);
}
static void arch_user_access_end(void) {
    if (in_kernel) reachable(false);
}

#include "../adapters/arch/x86_32/syscall_block.c"
#include "../ports/inbound/syscall_mem.c"

#define SPACE 0x00ABC000ULL
static enum { NOT_THERE, READ_ONLY, WRITABLE } page_is[PAGES];

uint64_t mmu_current_space(void) { return SPACE; }
bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool require_write) {
    assert(space == SPACE);
    uint64_t page = (vaddr - (uintptr_t)memory) / 4096;
    return vaddr >= (uintptr_t)memory && page < PAGES && page_is[page] >= (require_write ? WRITABLE : READ_ONLY);
}

/* A task that faults ends, and the scheduler says what this CPU runs instead. */
static struct exo_fault reported;
static unsigned faults;
static uint64_t next_frame;
uint64_t exo_user_fault(struct trapframe *tf, const struct exo_fault *fault) {
    (void)tf;
    reported = *fault;
    faults++;
    uint64_t next = next_frame;
    next_frame = 0;
    return next;
}

/* ---- A call from user_syscall.h to syscall_block.c and back ---- */
enum { FIRST_CALL = 0x4000, NOTHING = FIRST_CALL, ECHO, EXTRA_ALL, EXTRA_ONE };
#define A 0x8899AABBCCDDEEF1ULL
#define B 0x0123456789ABCDEFULL
#define C 0xFFFFFFFF00000002ULL
#define D 0x00000003FFFFFFFFULL
static uint64_t seen[5];

static void dispatch(struct trapframe *tf) {
    uint64_t number = arch_syscall_number(tf);
    seen[0] = number;
    for (unsigned i = 0; i < 4; i++) seen[i + 1] = arch_syscall_arg(tf, i);
    if (number == EXTRA_ALL) {
        arch_syscall_return_extra(tf, 1, B);
        arch_syscall_return_extra(tf, 2, C);
        arch_syscall_return_extra(tf, 3, D);
    }
    if (number == EXTRA_ONE) arch_syscall_return_extra(tf, 2, D);
    arch_syscall_return(tf, ~A);
    assert(arch_syscall_result(tf) == ~A && arch_syscall_arg(tf, 4) == 0);
}

static void on_call(int signal, siginfo_t *info, void *context) {
    (void)signal; (void)info;
    greg_t *regs = ((ucontext_t *)context)->uc_mcontext.gregs;
    struct trapframe tf;
    memset(&tf, 0xEE, sizeof(tf)); /* what a stack holds; the entry clears `results` alone */
    tf.results = 0;
    tf.eax = (uint32_t)regs[REG_EAX]; tf.ecx = (uint32_t)regs[REG_ECX]; tf.edx = (uint32_t)regs[REG_EDX];
    struct exo_fault fault;
    in_kernel = true;
    reachable(false);
    assert(trap_syscall_arguments(&tf, &fault));
    dispatch(&tf);
    assert(trap_syscall_results((uintptr_t)&tf) == (uintptr_t)&tf);
    assert(tf.ecx == (uint32_t)regs[REG_ECX]); /* only EAX and EDX are not as they were */
    in_kernel = false;
    reachable(true);
    regs[REG_EAX] = (greg_t)tf.eax;
    regs[REG_EDX] = (greg_t)tf.edx;
}

/* The calls' blocks are to lie where the program's stack does, and under the address
 * sanitizer a local variable may lie elsewhere. */
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "detect_stack_use_after_return=0"; }

static void hand_calls_back(void) {
    static uint8_t signal_stack[64 * 1024] __attribute__((aligned(16)));
    const stack_t apart = {.ss_sp = signal_stack, .ss_size = sizeof(signal_stack)};
    assert(!sigaltstack(&apart, 0));
    struct sigaction action = {.sa_sigaction = on_call, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, FIRST_CALL, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = {.len = sizeof(filter) / sizeof(filter[0]), .filter = filter};
    assert(!sigaction(SIGSYS, &action, 0));
    assert(!prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
    assert(!prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program));
}

static void require_seen(uint64_t number, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    const uint64_t expected[5] = {number, a, b, c, d};
    assert(!memcmp(seen, expected, sizeof(seen)));
    memset(seen, 0x55, sizeof(seen));
}

/* The program's half keeps its block on its stack: the calls are made from one that lies in
 * the task's memory. */
static void calls(void) {
    assert(exo_syscall0(NOTHING) == ~A);
    require_seen(NOTHING, 0, 0, 0, 0);
    assert(exo_syscall1(ECHO, A) == ~A);
    require_seen(ECHO, A, 0, 0, 0);
    assert(exo_syscall2(ECHO, A, B) == ~A);
    require_seen(ECHO, A, B, 0, 0);
    assert(exo_syscall3(ECHO, A, B, C) == ~A);
    require_seen(ECHO, A, B, C, 0);
    assert(exo_syscall4(ECHO, A, B, C, D) == ~A);
    require_seen(ECHO, A, B, C, D);
    uint64_t extra[3] = {1, 1, 1};
    assert(exo_syscall1_extra(EXTRA_ALL, A, extra) == ~A);
    require_seen(EXTRA_ALL, A, 0, 0, 0);
    assert(extra[0] == B && extra[1] == C && extra[2] == D);
    assert(exo_syscall1_extra(EXTRA_ONE, A, extra) == ~A && !extra[0] && extra[1] == D && !extra[2]);
}

static void test_both_halves(void) {
    static ucontext_t here, there;
    hand_calls_back();
    assert(!getcontext(&there));
    there.uc_stack.ss_sp = memory;
    there.uc_stack.ss_size = PAGES * 4096;
    there.uc_link = &here;
    makecontext(&there, calls, 0);
    assert(!swapcontext(&here, &there));
}

/* ---- The kernel's half alone: blocks that are not the task's ---- */
static struct trapframe call_at(uint32_t block) {
    struct trapframe tf;
    memset(&tf, 0xEE, sizeof(tf));
    tf.results = 0;
    tf.vector = 0x80;
    tf.eip = 0x40000777;
    tf.ecx = block;
    return tf;
}

static void require_refused(uint32_t block) {
    struct trapframe tf = call_at(block);
    struct exo_fault fault;
    memset(&fault, 0xEE, sizeof(fault));
    assert(!trap_syscall_arguments(&tf, &fault));
    assert(fault.number == 0x80 && fault.has_address && fault.address == block && fault.pc == 0x40000777);
    assert(fault.name && !fault.code);
    for (unsigned i = 0; i < 4; i++) assert(!arch_syscall_arg(&tf, i));
}

static void test_refused_blocks(void) {
    const uint32_t start = (uint32_t)(uintptr_t)memory;
    page_is[1] = READ_ONLY;
    page_is[2] = NOT_THERE;
    require_refused(1);
    require_refused(0x00100000);          /* the kernel's image */
    require_refused(0x3FFFFFF0);          /* up to the first user address and over it */
    require_refused(0x80000000);
    require_refused(0xFFFFFFF0);
    require_refused(start + 4096);        /* read-only */
    require_refused(start + 4096 - 8);    /* its last value read-only */
    require_refused(start + 3 * 4096 - 8);
    require_refused(start + 2 * 4096);    /* not there */

    /* To the last byte of a page, and at no particular alignment. */
    struct trapframe tf = call_at(start + 4096 - 32);
    struct exo_fault fault;
    memset(memory + 4096 - 33, 0x11, 33);
    assert(trap_syscall_arguments(&tf, &fault) && arch_syscall_arg(&tf, 3) == 0x1111111111111111ULL);
    tf = call_at(start + 4096 - 33);
    assert(trap_syscall_arguments(&tf, &fault));

    /* What the task writes once the call has begun is not what the kernel works on. */
    memset(memory, 0x22, 64);
    tf = call_at(start);
    assert(trap_syscall_arguments(&tf, &fault));
    memset(memory, 0x33, 64);
    assert(arch_syscall_arg(&tf, 0) == 0x2222222222222222ULL);
}

static void test_results(void) {
    const uint32_t start = (uint32_t)(uintptr_t)memory;
    page_is[1] = page_is[2] = WRITABLE;
    /* Nothing to run, and nothing to give. */
    assert(trap_syscall_results(0) == 0);
    struct trapframe quiet = call_at(1);
    faults = 0;
    assert(trap_syscall_results((uintptr_t)&quiet) == (uintptr_t)&quiet && !faults);

    /* The results asked for, where they belong; the rest of the block and what lies round
     * it as it was; and once. */
    memset(memory, 0x44, 64);
    struct trapframe tf = call_at(start + 8);
    arch_syscall_return_extra(&tf, 1, B);
    arch_syscall_return_extra(&tf, 3, D);
    arch_syscall_return_extra(&tf, 0, 9);
    arch_syscall_return_extra(&tf, 4, 9);
    arch_syscall_return_extra(&tf, 32, 9);
    assert(tf.ecx == start + 8 && tf.eax == 0xEEEEEEEE && tf.edx == 0xEEEEEEEE);
    assert(trap_syscall_results((uintptr_t)&tf) == (uintptr_t)&tf && !tf.results && !faults);
    uint64_t now[8], expected[8];
    memset(expected, 0x44, sizeof(expected));
    expected[2] = B;
    expected[4] = D;
    memcpy(now, memory, sizeof(now));
    assert(!memcmp(now, expected, sizeof(now)));
    memset(memory, 0x44, 64);
    assert(trap_syscall_results((uintptr_t)&tf) == (uintptr_t)&tf && memory[16] == 0x44);

    /* A block that is gone by then, or that was never named, ends the task; what runs in
     * its place is given its own, and may end in the same way. */
    const uint32_t gone[] = {start + 4096, 0, 0x00100000};
    for (unsigned i = 0; i < 3; i++) {
        page_is[1] = READ_ONLY;
        struct trapframe ends = call_at(gone[i]), follows = call_at(start);
        arch_syscall_return_extra(&ends, 1, A);
        arch_syscall_return_extra(&follows, 1, C);
        faults = 0;
        next_frame = (uintptr_t)&follows;
        assert(trap_syscall_results((uintptr_t)&ends) == (uintptr_t)&follows && faults == 1);
        assert(reported.has_address && reported.address == gone[i]);
        uint64_t given;
        memcpy(&given, memory + 8, 8);
        assert(given == C && !follows.results);
        memset(memory, 0x44, 64);
        arch_syscall_return_extra(&ends, 1, A);
        assert(trap_syscall_results((uintptr_t)&ends) == 0 && faults == 2); /* and nothing follows */
    }
}

int main(void) {
    assert(mmap(memory, PAGES * 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == memory);
    for (unsigned i = 0; i < PAGES; i++) page_is[i] = WRITABLE;
    test_both_halves();
    assert(windows);
    test_refused_blocks();
    test_results();

    /* test_frame_arch.h, which the tests of the shared syscall layer build frames with,
     * says the same of a frame as the kernel's half does. */
    struct trapframe tf = test_syscall_frame(7, A, B, C, D);
    assert(arch_syscall_number(&tf) == 7 && arch_syscall_arg(&tf, 0) == A && arch_syscall_arg(&tf, 1) == B);
    assert(arch_syscall_arg(&tf, 2) == C && arch_syscall_arg(&tf, 3) == D);
    arch_syscall_return(&tf, D);
    for (unsigned i = 1; i < 4; i++) arch_syscall_return_extra(&tf, i, A + i);
    assert(test_syscall_result(&tf) == D && test_syscall_result_extra(&tf, 0) == 0);
    for (unsigned i = 1; i < 4; i++) assert(test_syscall_result_extra(&tf, i) == A + i);
    puts("32-bit x86 syscall tests passed");
    return 0;
}
