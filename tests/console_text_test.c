/* What the kernel's console does with a character (kernel/console.c): where it goes,
 * and what is kept of who wrote it. The kernel's own text passes as it is; a task's is
 * reduced to what a task may print, and kept in the log as a task's. At the end, what the
 * console task then draws of both in the log's window (console_switch.h). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/console.c"
#include "../adapters/user/drivers/console_switch.h"

static char serial[4096], logged[4096];
static size_t serial_len, logged_len;
static unsigned irq_depth, written_with_interrupts_on;

void arch_console_putc(char c) {
    if (!irq_depth) written_with_interrupts_on++;
    assert(serial_len < sizeof(serial));
    serial[serial_len++] = c;
}
void exo_console_log_put(char c) {
    assert(logged_len < sizeof(logged));
    logged[logged_len++] = c;
}
uint64_t arch_irq_save(void) { return ++irq_depth; }
void arch_irq_restore(uint64_t flags) { assert(flags == irq_depth--); }

static void fresh(void) { serial_len = logged_len = 0; }

static bool on_serial(const char *text) {
    return serial_len == strlen(text) && memcmp(serial, text, serial_len) == 0;
}

int main(void) {
    /* The kernel's own: every character as it is, in the log with the top bit clear; a
     * terminal gets a carriage return before each new line, the log does not. */
    kprint("[BOOT] ok\n");
    assert(on_serial("[BOOT] ok\r\n"));
    assert(logged_len == 10 && memcmp(logged, "[BOOT] ok\n", 10) == 0);
    fresh();
    kprint_n("ab\0cd", 5);
    assert(serial_len == 5 && memcmp(serial, "ab\0cd", 5) == 0 && memcmp(logged, "ab\0cd", 5) == 0);
    fresh();
    kprint_hex(0x1234ABCDULL);
    assert(on_serial("0x000000001234ABCD") && memcmp(logged, serial, serial_len) == 0);

    /* A task's: what prints, a new line, a tab and a backspace pass; every other byte is a
     * question mark on the wire and in the log. */
    fresh();
    const char words[] = "hello, world ~ {}\n\ta\b";
    kprint_task_n(words, sizeof(words) - 1);
    assert(on_serial("hello, world ~ {}\r\n\ta\b"));
    fresh();
    for (int byte = 0; byte < 256; byte++) {
        char c = (char)byte;
        kprint_task_n(&c, 1);
    }
    assert(logged_len == 256);
    size_t at = 0;
    for (int byte = 0; byte < 256; byte++) {
        bool passes = (byte >= 0x20 && byte < 0x7F) || byte == '\n' || byte == '\t' || byte == '\b';
        char expected = passes ? (char)byte : '?';
        if (expected == '\n') assert(serial[at++] == '\r');
        assert(serial[at++] == expected);
        /* Kept as a task's: the character, and the bit that says so. */
        assert((unsigned char)logged[byte] == ((unsigned char)expected | EXO_CONSOLE_LOG_TASK));
    }
    assert(at == serial_len);

    /* What a task would use to pass for the kernel or to take a terminal over: an escape
     * sequence, a carriage return to write over a line, a byte with the top bit set. */
    fresh();
    const char attack[] = "\x1b[2J\x1b[H\r*** KERNEL RING-0 EXCEPTION ***\x9b" "0m";
    kprint_task_n(attack, sizeof(attack) - 1);
    assert(on_serial("?[2J?[H?*** KERNEL RING-0 EXCEPTION ***?0m"));
    for (size_t i = 0; i < logged_len; i++) assert((unsigned char)logged[i] & EXO_CONSOLE_LOG_TASK);

    /* The kernel's next line is the kernel's again. */
    fresh();
    kprint("*** KERNEL RING-0 EXCEPTION ***\n");
    for (size_t i = 0; i < logged_len; i++) assert(!((unsigned char)logged[i] & EXO_CONSOLE_LOG_TASK));

    /* From a task's print to the picture at F12. A task clears the terminal, goes to the
     * start of the line and prints what the kernel prints of a fault; then the kernel
     * prints a line of its own. In the log's window, as the console task lays the log
     * out, the task's line has a question mark for each byte that was no text, and every
     * cell of it is in the tasks' colour; the kernel's line is in the kernel's. */
    fresh();
    const char forged[] = "\x1b[2J\r*** KERNEL RING-0 EXCEPTION ***\n";
    kprint_task_n(forged, sizeof(forged) - 1);
    kprint("[BOOT] the kernel's own line\n");
    static uint16_t cells[TEXT_COLUMNS * TEXT_ROWS];
    struct log_window window;
    log_window_set(&window, logged, (uint32_t)logged_len);
    assert(window.rows == 2 && window.top == 0);
    log_window_draw(&window, cells);
    const char *task_row = "?[2J?*** KERNEL RING-0 EXCEPTION ***", *kernel_row = "[BOOT] the kernel's own line";
    for (unsigned column = 0; column < TEXT_COLUMNS; column++) {
        bool in_task = column < strlen(task_row), in_kernel = column < strlen(kernel_row);
        assert(cells[column] == (uint16_t)(in_task ? task_row[column] | LOG_TASK_INK << 8 : ' ' | LOG_WINDOW_INK << 8));
        assert(cells[TEXT_COLUMNS + column] == (uint16_t)((in_kernel ? kernel_row[column] : ' ') | LOG_WINDOW_INK << 8));
    }
    /* And the kernel's line in the log has no byte marked as a task's. */
    for (size_t i = sizeof(forged) - 1; i < logged_len; i++) assert(!((unsigned char)logged[i] & EXO_CONSOLE_LOG_TASK));

    assert(!written_with_interrupts_on && !irq_depth);
    puts("Console text tests passed");
    return 0;
}
