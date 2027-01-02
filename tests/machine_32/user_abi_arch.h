/* The user programs of a machine of 32 bits, for host tests: the loader's second build
 * (make test-spawn), and every test that is built with BITS=32. */
#ifndef _TEST_MACHINE_32_USER_ABI_ARCH_H_
#define _TEST_MACHINE_32_USER_ABI_ARCH_H_
#define ARCH_USER_VADDR_MAX 0x80000000ULL
#define ARCH_ELF_MACHINE    243
/* ELFCLASS32 */
#define ARCH_ELF_CLASS      1
#endif /* !_TEST_MACHINE_32_USER_ABI_ARCH_H_ */
