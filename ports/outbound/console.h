#ifndef _CONSOLE_H_
#define _CONSOLE_H_

#include <stdint.h>
#include <stddef.h>

/* The kernel's text output (kernel/console.c). Safe from any context: each call writes
 * its whole text with interrupts off on the calling CPU. */
void kprint(const char *s);
void kprint_n(const char *s, size_t len);
/* `len` bytes of a task's, already copied out of its memory: what of them a task may put
 * on the console, each kept in the console log as a task's and not the kernel's. */
void kprint_task_n(const char *s, size_t len);
void kprint_hex(uint64_t val);

/* The device behind it, provided by the architecture (COM1 on x86_64). */
void arch_console_init(void);
/* Write one byte, waiting until the device takes it. Called with interrupts off. */
void arch_console_putc(char c);

#endif /* !_CONSOLE_H_ */
