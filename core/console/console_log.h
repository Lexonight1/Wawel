#ifndef EXO_CONSOLE_LOG_H
#define EXO_CONSOLE_LOG_H

#include <stddef.h>
#include <stdint.h>

/* The console log: the last EXO_CONSOLE_LOG_CHARS characters the kernel's console was
 * given, kept so that they can be read again after they have left the serial port.
 *
 * Every character has a position: the first one of the boot is 0, and positions only
 * grow. A reader keeps the position it has read up to and asks for what follows.
 *
 * Writing takes no lock, because the console is written from places that hold none (a
 * kernel fault is reported without the kernel lock, by a CPU that may be the one holding
 * it), and from any number of CPUs at once. Reading is for one reader at a time; the
 * syscall that reads holds the kernel lock. Positions are counted whole by the reader:
 * after more than four thousand million characters with no read between them, every
 * position from there on is a multiple of 2^32 too low, and nothing else is wrong. */
#define EXO_CONSOLE_LOG_CHARS 16384u

/* Whose a character is. The kernel's own text is ASCII, and a task's is made ASCII before
 * it is kept (kernel/console.c), so the top bit of a kept character is free to say that a
 * task wrote it: a reader shows the two apart and takes the bit off the character. A
 * line a task prints to look like the kernel's is then still the task's in the log. */
#define EXO_CONSOLE_LOG_TASK 0x80

/* Keep one character. Any context, any CPU, no lock. */
void exo_console_log_put(char c);

/* Copy up to `max` characters that follow position *offset into `out`, set *offset to
 * the position after the last one copied, and return how many were copied.
 *
 * A position the log no longer holds is moved up to the oldest one it does hold, so
 * (*offset after) - (count) - (*offset before) is how many characters the caller missed.
 * A position beyond the end is moved down to the end: reading from UINT64_MAX returns
 * nothing and says where the end is.
 *
 * It stops early at a character that a CPU has been given a position for and has not
 * yet written, so 0 means "nothing more can be read now", not always "the end". */
size_t exo_console_log_read(uint64_t *offset, char *out, size_t max);

#endif /* !EXO_CONSOLE_LOG_H */
