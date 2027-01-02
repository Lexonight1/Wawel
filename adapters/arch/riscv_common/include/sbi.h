#ifndef _ARCH_RISCV_COMMON_SBI_H_
#define _ARCH_RISCV_COMMON_SBI_H_

/* Calls into the firmware below the kernel (the RISC-V Supervisor Binary Interface
 * Specification, version 2.0): the extension in a7, the function in a6, arguments from
 * a0, and an error and a value back in a0 and a1. Every other register is preserved. */
struct sbi_result {
    long error; /* 0 for success */
    long value;
};

static inline struct sbi_result sbi_call3(unsigned long extension, unsigned long function,
                                          unsigned long arg0, unsigned long arg1,
                                          unsigned long arg2) {
    register unsigned long a0 __asm__("a0") = arg0;
    register unsigned long a1 __asm__("a1") = arg1;
    register unsigned long a2 __asm__("a2") = arg2;
    register unsigned long a6 __asm__("a6") = function;
    register unsigned long a7 __asm__("a7") = extension;
    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1) : "r"(a2), "r"(a6), "r"(a7) : "memory");
    return (struct sbi_result){(long)a0, (long)a1};
}

static inline struct sbi_result sbi_call(unsigned long extension, unsigned long function,
                                         unsigned long arg0, unsigned long arg1) {
    return sbi_call3(extension, function, arg0, arg1, 0);
}

#define SBI_BASE                  0x10UL
#define SBI_BASE_PROBE_EXTENSION  3UL        /* value: 0 if the firmware lacks arg0 */
#define SBI_DEBUG_CONSOLE         0x4442434EUL /* "DBCN" */
#define SBI_DEBUG_CONSOLE_WRITE_BYTE 2UL     /* returns once the byte is written */
#define SBI_LEGACY_PUTCHAR        0x01UL     /* superseded by the debug console */
#define SBI_TIME                  0x54494D45UL /* "TIME" */
#define SBI_TIME_SET_TIMER        0UL        /* a timer interrupt when the time CSR reaches arg0 */
#define SBI_HART_STATE            0x48534DUL /* "HSM" */
#define SBI_HART_START            0UL        /* start hart arg0 at address arg1, with arg2 in its a1 */
#define SBI_IPI                   0x735049UL /* "sPI" */
#define SBI_IPI_SEND              0UL        /* a software interrupt to the harts of mask arg0, counted from hart arg1 */

#endif /* !_ARCH_RISCV_COMMON_SBI_H_ */
