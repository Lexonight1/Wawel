/* A machine without floating-point registers, for the tests of the scheduler that are
 * about something else; tests/sched_fpu_test.c has one with them. */
#include "fpu.h"

bool arch_fpu_start(struct trapframe *tf) { (void)tf; return false; }
void arch_fpu_save(uint32_t slot) { (void)slot; }
void arch_fpu_load(uint32_t slot) { (void)slot; }
