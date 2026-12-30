#include "console.h"
#include "console/console_log.h"
#include "smp.h"

/* One character to the serial port and into the console log, which also keeps whose it
 * was: `writer` is 0 for the kernel's own and EXO_CONSOLE_LOG_TASK for a task's. A
 * terminal wants a carriage return before each line feed. */
static void put(char c, char writer) {
    exo_console_log_put((char)(c | writer));
    if (c == '\n') arch_console_putc('\r');
    arch_console_putc(c);
}

void kprint(const char *s) {
    uint64_t flags = arch_irq_save();
    while (*s) put(*s++, 0);
    arch_irq_restore(flags);
}

void kprint_n(const char *s, size_t len) {
    uint64_t flags = arch_irq_save();
    for (size_t i = 0; i < len; i++) put(s[i], 0);
    arch_irq_restore(flags);
}

/* What a task may put on the console: the characters that print, a new line, a tab, and
 * the backspace a shell rubs a character out with. Anything else could move a terminal's
 * cursor, clear it, or make a line of the task's look like another's; and a byte above
 * ASCII would be read back out of the log as the kernel's own. It becomes a question
 * mark. */
static char task_char(char c) {
    unsigned char byte = (unsigned char)c;
    return (byte >= 0x20 && byte < 0x7F) || c == '\n' || c == '\t' || c == '\b' ? c : '?';
}

void kprint_task_n(const char *s, size_t len) {
    uint64_t flags = arch_irq_save();
    for (size_t i = 0; i < len; i++) put(task_char(s[i]), (char)EXO_CONSOLE_LOG_TASK);
    arch_irq_restore(flags);
}

void kprint_hex(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    uint64_t flags = arch_irq_save();
    put('0', 0);
    put('x', 0);
    for (int shift = 60; shift >= 0; shift -= 4) put(hex[(val >> shift) & 0xF], 0);
    arch_irq_restore(flags);
}
