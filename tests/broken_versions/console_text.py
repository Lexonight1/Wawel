"""Broken versions of what the kernel's console does with a character: what of a task's
text passes, and what the log keeps of who wrote it.

Run it: python3 tests/broken_versions.py tests/broken_versions/console_text.py"""
TARGET = "test-console-text"
F = 'kernel/console.c'
OK = "    return (byte >= 0x20 && byte < 0x7F) || c == '\\n' || c == '\\t' || c == '\\b' ? c : '?';"
BROKEN = [
    (F, "a task's control characters pass", OK, OK.replace("byte >= 0x20", "byte >= 0x01")),
    (F, "a task's escape passes", OK, OK.replace("c == '\\b' ?", "c == '\\b' || c == 0x1b ?")),
    (F, "a task's carriage return passes", OK, OK.replace("c == '\\b' ?", "c == '\\b' || c == '\\r' ?")),
    (F, "a task's delete character passes", OK, OK.replace("byte < 0x7F", "byte <= 0x7F")),
    (F, "a task's bytes above ASCII pass", OK, OK.replace("byte < 0x7F", "byte != 0x7F")),
    (F, "a task's new line is refused", OK, OK.replace("c == '\\n' || ", "")),
    (F, "a task's tab is refused", OK, OK.replace("c == '\\t' || ", "")),
    (F, "a task's backspace is refused", OK, OK.replace(" || c == '\\b'", "")),
    (F, "a task's space is refused", OK, OK.replace("byte >= 0x20", "byte > 0x20")),
    (F, "what is refused is dropped as a space", OK, OK.replace("? c : '?'", "? c : ' '")),
    (F, "a task's text is not reduced at all",
     "put(task_char(s[i]), (char)EXO_CONSOLE_LOG_TASK);", "put(s[i], (char)EXO_CONSOLE_LOG_TASK);"),
    (F, "a task's text is kept as the kernel's",
     "put(task_char(s[i]), (char)EXO_CONSOLE_LOG_TASK);", "put(task_char(s[i]), 0);"),
    (F, "the kernel's text is kept as a task's",
     "    while (*s) put(*s++, 0);", "    while (*s) put(*s++, (char)EXO_CONSOLE_LOG_TASK);"),
    (F, "the mark of who wrote it goes out on the serial port",
     "    if (c == '\\n') arch_console_putc('\\r');\n    arch_console_putc(c);",
     "    if (c == '\\n') arch_console_putc('\\r');\n    arch_console_putc((char)(c | writer));"),
    (F, "the log is not told who wrote a character",
     "    exo_console_log_put((char)(c | writer));", "    exo_console_log_put(c);"),
    (F, "a new line goes to a terminal without a carriage return",
     "    if (c == '\\n') arch_console_putc('\\r');\n", ""),
    (F, "a task's text is written with interrupts on",
     "    uint64_t flags = arch_irq_save();\n    for (size_t i = 0; i < len; i++) put(task_char(s[i]), (char)EXO_CONSOLE_LOG_TASK);\n    arch_irq_restore(flags);",
     "    for (size_t i = 0; i < len; i++) put(task_char(s[i]), (char)EXO_CONSOLE_LOG_TASK);"),
    (F, "a number is printed without its 0x",
     "    put('0', 0);\n    put('x', 0);\n", ""),
]
