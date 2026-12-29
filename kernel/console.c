#include "console.h"
#include "console/console_log.h"
#include "smp.h"

/* A terminal wants a carriage return before each line feed. */
static void put(char c) {
    exo_console_log_put(c);
    if (c == '\n') arch_console_putc('\r');
    arch_console_putc(c);
}

void kprint(const char *s) {
    uint64_t flags = arch_irq_save();
    while (*s) put(*s++);
    arch_irq_restore(flags);
}

void kprint_n(const char *s, size_t len) {
    uint64_t flags = arch_irq_save();
    for (size_t i = 0; i < len; i++) put(s[i]);
    arch_irq_restore(flags);
}

void kprint_hex(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    uint64_t flags = arch_irq_save();
    put('0');
    put('x');
    for (int shift = 60; shift >= 0; shift -= 4) put(hex[(val >> shift) & 0xF]);
    arch_irq_restore(flags);
}
