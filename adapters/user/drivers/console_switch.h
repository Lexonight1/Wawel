#ifndef _ADAPTERS_USER_DRIVERS_CONSOLE_SWITCH_H_
#define _ADAPTERS_USER_DRIVERS_CONSOLE_SWITCH_H_

#include <stdbool.h>
#include <stdint.h>
#include "console_ring.h"
#include "console/console_log.h"
#include "text_cells.h"

/* What the console task (console_task.c) decides, apart from being a task: which of the
 * consoles a key is for and what it does there, and how the window on the kernel's
 * console log is laid out on the display's text cells. There are three consoles: the
 * shell's, whose cells the shell writes whether or not they are shown; the sign-in
 * console (console_sign_in.h), which this task alone draws; and the log's window, which
 * is made from the log each time it is read and is shown only to who has signed in.
 * reference/consoles.md and reference/sign-in.md have what other systems do. */

enum console_shown {
    CONSOLE_SHELL,   /* the shell's console */
    CONSOLE_LOG,     /* the window on the console log */
    CONSOLE_SIGN_IN, /* the sign-in console */
};

enum console_action {
    CONSOLE_DROP,           /* the key means nothing on the console that is shown */
    CONSOLE_TYPE,           /* a character for the shell */
    CONSOLE_OPEN_LOG,       /* show the log's window, with the log as it is now */
    CONSOLE_READ_LOG,       /* read the log again */
    CONSOLE_SCROLL_UP,
    CONSOLE_SCROLL_DOWN,
    CONSOLE_BACK_TO_SHELL,  /* show the shell's console again */
    CONSOLE_OPEN_SIGN_IN,   /* show the sign-in console */
    CONSOLE_SIGN_OUT,       /* nobody is signed in from here on, and the sign-in console says so */
    CONSOLE_PASSWORD_CHAR,  /* a character of the password being typed */
    CONSOLE_PASSWORD_ERASE, /* its last character is taken back */
    CONSOLE_PASSWORD_ENTER, /* the password is complete: check it */
};

/* What `ch`, as it came out of the console input ring, does while `shown` is on the
 * display and somebody has signed in or nobody has. A key goes to the console that is
 * shown and to no other: nothing typed at the sign-in console or at the log's window
 * reaches the shell, and no key of the console's (console_ring.h) ever does, at any
 * console. That is what makes F11 the key to press before a password is typed: no
 * program can be given it, so the console it shows is the system's own.
 *
 * F11 shows the sign-in console, and signs out whoever has signed in. F12 shows the log's
 * window to who has signed in, and the sign-in console to who has not. F10 shows the
 * shell's console. */
static inline enum console_action console_key_action(enum console_shown shown, bool signed_in, char ch) {
    uint8_t key = (uint8_t)ch;
    if (key == CONSOLE_KEY_F11 && signed_in) return CONSOLE_SIGN_OUT;
    switch (shown) {
    case CONSOLE_SHELL:
        if (key == CONSOLE_KEY_F12) return signed_in ? CONSOLE_OPEN_LOG : CONSOLE_OPEN_SIGN_IN;
        if (key == CONSOLE_KEY_F11) return CONSOLE_OPEN_SIGN_IN;
        return console_ring_is_key(ch) ? CONSOLE_DROP : CONSOLE_TYPE;
    case CONSOLE_LOG:
        /* The window is for who has signed in: without that, any key leaves it. */
        if (!signed_in) return CONSOLE_BACK_TO_SHELL;
        switch (key) {
        case CONSOLE_KEY_F10:
        case CONSOLE_KEY_F12:       return CONSOLE_BACK_TO_SHELL;
        case '\n':
        case 'r':                   return CONSOLE_READ_LOG;
        case CONSOLE_KEY_PAGE_UP:   return CONSOLE_SCROLL_UP;
        case CONSOLE_KEY_PAGE_DOWN: return CONSOLE_SCROLL_DOWN;
        default:                    return CONSOLE_DROP;
        }
    case CONSOLE_SIGN_IN:
        if (key == CONSOLE_KEY_F10 || key == CONSOLE_KEY_F11) return CONSOLE_BACK_TO_SHELL;
        if (key == CONSOLE_KEY_F12) return signed_in ? CONSOLE_OPEN_LOG : CONSOLE_DROP;
        if (signed_in) return CONSOLE_DROP;
        if (key == '\n') return CONSOLE_PASSWORD_ENTER;
        if (key == '\b') return CONSOLE_PASSWORD_ERASE;
        return key >= 0x20 && key < 0x7F ? CONSOLE_PASSWORD_CHAR : CONSOLE_DROP;
    }
    return CONSOLE_DROP;
}

/* A console is shown by copying its cells to the display, each read once, from the first
 * to the last: the shell goes on writing its own while this runs, and rings its doorbell
 * when it has. */
static inline void console_show_cells(volatile uint16_t *display, const volatile uint16_t *cells) {
    for (uint32_t i = 0; i < TEXT_COLUMNS * TEXT_ROWS; i++) display[i] = cells[i];
}

/* The log's window: the text in the rows above, and in the last row what is shown and
 * which keys do what. */
#define LOG_WINDOW_ROWS  (TEXT_ROWS - 1)
#define LOG_WINDOW_INK   0x07U /* light grey on black: the kernel's own text */
#define LOG_TASK_INK     0x03U /* cyan on black: what a task printed */
#define LOG_STATUS_INK   0x70U /* black on light grey */

struct log_window {
    const char *text; /* what was read out of the log; this window only reads it */
    uint32_t length;
    uint32_t rows;    /* how many rows the text takes */
    uint32_t top;     /* the first of them that is shown */
};

static inline uint16_t log_window_cell(char ch, uint16_t ink) {
    return (uint16_t)((uint8_t)ch | ink << 8);
}

/* Lay the text out in rows of TEXT_COLUMNS, as a terminal would show it: a line feed
 * ends a row, a backspace steps back within one, a row that is full goes on in the next,
 * and a byte that is no printable character is shown as '?'. The text is the log's: the
 * top bit of each byte says a task wrote the character (console_log.h), and such a
 * character is shown in the tasks' colour, so a line a task printed to look like the
 * kernel's does not look like it here. The cells of rows `top` to
 * `top` + LOG_WINDOW_ROWS - 1 are written into `cells`, if it is not null. Returns how
 * many rows the text takes: one more than the last row a character was put in. */
static inline uint32_t log_window_layout(const char *text, uint32_t length, uint32_t top,
                                         uint16_t *cells) {
    uint32_t row = 0, column = 0, rows = 0;
    for (uint32_t i = 0; i < length; i++) {
        char ch = (char)(text[i] & ~EXO_CONSOLE_LOG_TASK);
        uint16_t ink = text[i] & EXO_CONSOLE_LOG_TASK ? LOG_TASK_INK : LOG_WINDOW_INK;
        if (ch == '\n') {
            row++;
            column = 0;
            continue;
        }
        if (ch == '\b') {
            if (column) column--;
            continue;
        }
        if (column == TEXT_COLUMNS) {
            row++;
            column = 0;
        }
        if ((uint8_t)ch < 0x20 || (uint8_t)ch > 0x7E) ch = '?';
        if (cells && row >= top && row - top < LOG_WINDOW_ROWS)
            cells[(row - top) * TEXT_COLUMNS + column] = log_window_cell(ch, ink);
        column++;
        rows = row + 1;
    }
    return rows;
}

/* The highest row the window can begin with: the one that puts the text's last row in
 * the window's last. */
static inline uint32_t log_window_last_top(const struct log_window *window) {
    return window->rows > LOG_WINDOW_ROWS ? window->rows - LOG_WINDOW_ROWS : 0;
}

/* The window on `text`, as just read: it shows the end, which is the newest. */
static inline void log_window_set(struct log_window *window, const char *text, uint32_t length) {
    window->text = text;
    window->length = length;
    window->rows = log_window_layout(text, length, 0, 0);
    window->top = log_window_last_top(window);
}

/* One step up or down: a window's height less one row, which stays in sight. Never
 * above the first row, nor below where the last row is the window's last. */
static inline void log_window_scroll(struct log_window *window, bool up) {
    uint32_t step = LOG_WINDOW_ROWS - 1, last = log_window_last_top(window);
    if (up) window->top = window->top > step ? window->top - step : 0;
    else    window->top = last - window->top > step ? window->top + step : last;
}

/* Write `text` into the status row from `*column` on, as far as the row goes. */
static inline void log_status_text(uint16_t *row, uint32_t *column, const char *text) {
    for (; *text && *column < TEXT_COLUMNS; text++)
        row[(*column)++] = log_window_cell(*text, LOG_STATUS_INK);
}

static inline void log_status_number(uint16_t *row, uint32_t *column, uint32_t number) {
    char digits[11];
    unsigned count = 0;
    do digits[count++] = (char)('0' + number % 10); while (number /= 10);
    while (count && *column < TEXT_COLUMNS)
        row[(*column)++] = log_window_cell(digits[--count], LOG_STATUS_INK);
}

/* Draw the window into its picture: every cell of it is written. It is drawn blank
 * first, so not straight onto the display. */
static inline void log_window_draw(const struct log_window *window, uint16_t *cells) {
    for (uint32_t i = 0; i < TEXT_COLUMNS * LOG_WINDOW_ROWS; i++)
        cells[i] = log_window_cell(' ', LOG_WINDOW_INK);
    log_window_layout(window->text, window->length, window->top, cells);

    uint16_t *status = cells + TEXT_COLUMNS * LOG_WINDOW_ROWS;
    uint32_t column = 0, shown = window->top < window->rows ? window->rows - window->top : 0;
    if (shown > LOG_WINDOW_ROWS) shown = LOG_WINDOW_ROWS;
    log_status_text(status, &column, " Console log ");
    log_status_number(status, &column, shown ? window->top + 1 : 0);
    log_status_text(status, &column, "-");
    log_status_number(status, &column, window->top + shown);
    log_status_text(status, &column, " of ");
    log_status_number(status, &column, window->rows);
    log_status_text(status, &column, "  PgUp/PgDn scroll  Enter rereads  F10 back");
    while (column < TEXT_COLUMNS) status[column++] = log_window_cell(' ', LOG_STATUS_INK);
}

#endif /* !_ADAPTERS_USER_DRIVERS_CONSOLE_SWITCH_H_ */
