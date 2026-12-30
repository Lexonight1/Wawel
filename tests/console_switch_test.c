/* Host test of what the console task decides (adapters/user/drivers/console_switch.h):
 * what each key does on each console, and how the window on the console log is laid out,
 * scrolled and drawn. The layout is checked against a second one written here, a whole
 * screen of every row the text takes, for texts made of every kind of byte. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../adapters/user/drivers/console_switch.h"

#define CELLS (TEXT_COLUMNS * TEXT_ROWS)
#define BLANK ((uint16_t)(' ' | LOG_WINDOW_INK << 8))

/* Every key on each console, with nobody signed in and with somebody: named, and then
 * counted, so that no byte does anything that is not written here. */
#define ACTIONS (CONSOLE_PASSWORD_ENTER + 1)
static unsigned counted[ACTIONS];

static void count_keys(enum console_shown shown, bool signed_in) {
    memset(counted, 0, sizeof(counted));
    for (unsigned byte = 0; byte < 256; byte++) {
        enum console_action action = console_key_action(shown, signed_in, (char)byte);
        assert(action < ACTIONS);
        counted[action]++;
        /* A character is typed to the shell at the shell's console and nowhere else,
         * and a key of the console's never is. */
        assert((action == CONSOLE_TYPE) == (shown == CONSOLE_SHELL && byte < 0x80));
        /* Nothing shows, reads or moves the log's window for who has not signed in. */
        if (action == CONSOLE_OPEN_LOG || action == CONSOLE_READ_LOG ||
            action == CONSOLE_SCROLL_UP || action == CONSOLE_SCROLL_DOWN) assert(signed_in);
        /* A password is typed only at the sign-in console, by who has not signed in. */
        if (action == CONSOLE_PASSWORD_CHAR || action == CONSOLE_PASSWORD_ERASE ||
            action == CONSOLE_PASSWORD_ENTER) assert(shown == CONSOLE_SIGN_IN && !signed_in);
        /* F11 signs out whoever has signed in, at any console, and nothing else does. */
        assert((action == CONSOLE_SIGN_OUT) == (signed_in && byte == CONSOLE_KEY_F11));
    }
}

/* The counts of everything that is not dropped; the rest of the 256 must be. */
static void counts_are(unsigned type, unsigned open_log, unsigned read_log, unsigned scroll_up,
                       unsigned scroll_down, unsigned back, unsigned open_sign_in, unsigned sign_out,
                       unsigned password_char, unsigned erase, unsigned enter) {
    const unsigned wanted[ACTIONS] = {
        [CONSOLE_TYPE] = type, [CONSOLE_OPEN_LOG] = open_log, [CONSOLE_READ_LOG] = read_log,
        [CONSOLE_SCROLL_UP] = scroll_up, [CONSOLE_SCROLL_DOWN] = scroll_down,
        [CONSOLE_BACK_TO_SHELL] = back, [CONSOLE_OPEN_SIGN_IN] = open_sign_in,
        [CONSOLE_SIGN_OUT] = sign_out, [CONSOLE_PASSWORD_CHAR] = password_char,
        [CONSOLE_PASSWORD_ERASE] = erase, [CONSOLE_PASSWORD_ENTER] = enter,
    };
    unsigned named = 0;
    for (unsigned action = CONSOLE_DROP + 1; action < ACTIONS; action++) {
        assert(counted[action] == wanted[action]);
        named += wanted[action];
    }
    assert(counted[CONSOLE_DROP] == 256 - named);
}

#define KEY(shown, signed_in, ch) console_key_action(shown, signed_in, (char)(ch))

static void test_keys(void) {
    /* The shell's console, nobody signed in: F11 and F12 both lead to the sign-in console. */
    assert(KEY(CONSOLE_SHELL, false, CONSOLE_KEY_F12) == CONSOLE_OPEN_SIGN_IN);
    assert(KEY(CONSOLE_SHELL, false, CONSOLE_KEY_F11) == CONSOLE_OPEN_SIGN_IN);
    assert(KEY(CONSOLE_SHELL, false, CONSOLE_KEY_F10) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SHELL, false, CONSOLE_KEY_PAGE_UP) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SHELL, false, CONSOLE_KEY_PAGE_DOWN) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SHELL, false, 'r') == CONSOLE_TYPE);
    assert(KEY(CONSOLE_SHELL, false, '\n') == CONSOLE_TYPE);
    assert(KEY(CONSOLE_SHELL, false, '\b') == CONSOLE_TYPE);
    count_keys(CONSOLE_SHELL, false);
    counts_are(128, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0);

    /* Somebody signed in: F12 shows the log's window, F11 signs out. */
    assert(KEY(CONSOLE_SHELL, true, CONSOLE_KEY_F12) == CONSOLE_OPEN_LOG);
    assert(KEY(CONSOLE_SHELL, true, CONSOLE_KEY_F11) == CONSOLE_SIGN_OUT);
    assert(KEY(CONSOLE_SHELL, true, CONSOLE_KEY_F10) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SHELL, true, 'r') == CONSOLE_TYPE);
    count_keys(CONSOLE_SHELL, true);
    counts_are(128, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0);

    /* The log's window. */
    assert(KEY(CONSOLE_LOG, true, CONSOLE_KEY_F12) == CONSOLE_BACK_TO_SHELL);
    assert(KEY(CONSOLE_LOG, true, CONSOLE_KEY_F10) == CONSOLE_BACK_TO_SHELL);
    assert(KEY(CONSOLE_LOG, true, CONSOLE_KEY_F11) == CONSOLE_SIGN_OUT);
    assert(KEY(CONSOLE_LOG, true, CONSOLE_KEY_PAGE_UP) == CONSOLE_SCROLL_UP);
    assert(KEY(CONSOLE_LOG, true, CONSOLE_KEY_PAGE_DOWN) == CONSOLE_SCROLL_DOWN);
    assert(KEY(CONSOLE_LOG, true, '\n') == CONSOLE_READ_LOG);
    assert(KEY(CONSOLE_LOG, true, 'r') == CONSOLE_READ_LOG);
    assert(KEY(CONSOLE_LOG, true, 'R') == CONSOLE_DROP);
    assert(KEY(CONSOLE_LOG, true, 'l') == CONSOLE_DROP);
    count_keys(CONSOLE_LOG, true);
    counts_are(0, 0, 2, 1, 1, 2, 0, 1, 0, 0, 0);
    /* The window with nobody signed in is a state the console task never makes; if it
     * were ever shown so, every key would leave it. */
    count_keys(CONSOLE_LOG, false);
    counts_are(0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0);

    /* The sign-in console, nobody signed in: what prints is the password's, Enter checks
     * it, backspace takes a character back, F10 and F11 leave, F12 opens nothing. */
    assert(KEY(CONSOLE_SIGN_IN, false, CONSOLE_KEY_F10) == CONSOLE_BACK_TO_SHELL);
    assert(KEY(CONSOLE_SIGN_IN, false, CONSOLE_KEY_F11) == CONSOLE_BACK_TO_SHELL);
    assert(KEY(CONSOLE_SIGN_IN, false, CONSOLE_KEY_F12) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, false, CONSOLE_KEY_PAGE_UP) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, false, CONSOLE_KEY_PAGE_DOWN) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, false, '\n') == CONSOLE_PASSWORD_ENTER);
    assert(KEY(CONSOLE_SIGN_IN, false, '\b') == CONSOLE_PASSWORD_ERASE);
    assert(KEY(CONSOLE_SIGN_IN, false, ' ') == CONSOLE_PASSWORD_CHAR);
    assert(KEY(CONSOLE_SIGN_IN, false, '~') == CONSOLE_PASSWORD_CHAR);
    assert(KEY(CONSOLE_SIGN_IN, false, 'r') == CONSOLE_PASSWORD_CHAR);
    assert(KEY(CONSOLE_SIGN_IN, false, 0x1F) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, false, 0x7F) == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, false, '\t') == CONSOLE_DROP);
    count_keys(CONSOLE_SIGN_IN, false);
    counts_are(0, 0, 0, 0, 0, 2, 0, 0, 95, 1, 1);

    /* Somebody signed in: nothing is typed there, F12 shows the log, F11 signs out. */
    assert(KEY(CONSOLE_SIGN_IN, true, CONSOLE_KEY_F10) == CONSOLE_BACK_TO_SHELL);
    assert(KEY(CONSOLE_SIGN_IN, true, CONSOLE_KEY_F11) == CONSOLE_SIGN_OUT);
    assert(KEY(CONSOLE_SIGN_IN, true, CONSOLE_KEY_F12) == CONSOLE_OPEN_LOG);
    assert(KEY(CONSOLE_SIGN_IN, true, '\n') == CONSOLE_DROP);
    assert(KEY(CONSOLE_SIGN_IN, true, 'a') == CONSOLE_DROP);
    count_keys(CONSOLE_SIGN_IN, true);
    counts_are(0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0);
}

/* The test's own layout: every row the text takes, as a terminal would show it. A byte
 * of the log's text is a character and, in its top bit, whether a task wrote it; a cell
 * of the model is 0 where nothing was written. */
#define MODEL_ROWS 2048
static char model[MODEL_ROWS][TEXT_COLUMNS];
static uint16_t model_cell[MODEL_ROWS][TEXT_COLUMNS];
static uint32_t model_rows;

static void model_lay_out(const char *text, uint32_t length) {
    uint32_t row = 0, column = 0;
    memset(model, ' ', sizeof(model));
    memset(model_cell, 0, sizeof(model_cell));
    model_rows = 0;
    for (uint32_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char)text[i] & 0x7F;
        unsigned ink = (unsigned char)text[i] & 0x80 ? 0x03 : 0x07; /* cyan a task's, grey the kernel's */
        if (byte == '\n') { row++; column = 0; continue; }
        if (byte == '\b') { column -= column > 0; continue; }
        if (column == TEXT_COLUMNS) { row++; column = 0; }
        assert(row < MODEL_ROWS);
        model[row][column] = byte >= 0x20 && byte <= 0x7E ? (char)byte : '?';
        model_cell[row][column] = (uint16_t)((uint8_t)model[row][column] | ink << 8);
        column++;
        model_rows = row + 1;
    }
}

/* The window's picture, between two guards that nothing may write. */
static struct { uint16_t before[TEXT_COLUMNS]; uint16_t cells[CELLS]; uint16_t after[TEXT_COLUMNS]; } picture;
#define GUARD 0xDEADU

static void guards_set(void) {
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) picture.before[i] = picture.after[i] = GUARD;
    for (unsigned i = 0; i < CELLS; i++) picture.cells[i] = 0xFFFF; /* no cell a window draws */
}
static void guards_check(void) {
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) assert(picture.before[i] == GUARD && picture.after[i] == GUARD);
}

/* The status row as text; every cell of it must be in the status row's colours. */
static const char *status_text(void) {
    static char text[TEXT_COLUMNS + 1];
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) {
        uint16_t cell = picture.cells[TEXT_COLUMNS * LOG_WINDOW_ROWS + i];
        assert(cell >> 8 == LOG_STATUS_INK);
        text[i] = (char)cell;
    }
    int end = TEXT_COLUMNS;
    while (end > 0 && text[end - 1] == ' ') end--;
    text[end] = '\0';
    return text;
}

/* Draw `window` and require the picture to be the model's rows from the window's top,
 * every cell in the window's colours, and the status row to say which rows. */
static void check_drawn(const struct log_window *window) {
    char expected[TEXT_COLUMNS + 1];
    /* The text alone: laid out, it writes the cells of its characters in the window's
     * rows and no other cell, the status row's least of all. */
    guards_set();
    assert(log_window_layout(window->text, window->length, window->top, picture.cells) == model_rows);
    guards_check();
    for (uint32_t i = 0; i < CELLS; i++) {
        uint32_t row = window->top + i / TEXT_COLUMNS;
        uint16_t written = i / TEXT_COLUMNS < LOG_WINDOW_ROWS && row < model_rows ? model_cell[row][i % TEXT_COLUMNS] : 0;
        assert(picture.cells[i] == (written ? written : 0xFFFF));
    }

    guards_set();
    log_window_draw(window, picture.cells);
    guards_check();
    assert(window->rows == model_rows);
    for (uint32_t row = 0; row < LOG_WINDOW_ROWS; row++) {
        for (uint32_t column = 0; column < TEXT_COLUMNS; column++) {
            uint16_t wanted = window->top + row < model_rows ? model_cell[window->top + row][column] : 0;
            assert(picture.cells[row * TEXT_COLUMNS + column] == (wanted ? wanted : BLANK));
        }
    }
    uint32_t shown = model_rows > window->top ? model_rows - window->top : 0;
    if (shown > LOG_WINDOW_ROWS) shown = LOG_WINDOW_ROWS;
    snprintf(expected, sizeof(expected), " Console log %u-%u of %u  PgUp/PgDn scroll  Enter rereads  F10 back",
             shown ? window->top + 1 : 0, window->top + shown, model_rows);
    assert(strcmp(status_text(), expected) == 0);
}

/* A window on `text`: its rows are the model's, it begins at the end, and it is drawn
 * right there and at every place Page Up and Page Down take it to. */
static void check_text(const char *text, uint32_t length) {
    struct log_window window;
    model_lay_out(text, length);
    log_window_set(&window, text, length);
    assert(window.text == text && window.length == length && window.rows == model_rows);
    uint32_t last = model_rows > LOG_WINDOW_ROWS ? model_rows - LOG_WINDOW_ROWS : 0;
    assert(window.top == last && log_window_last_top(&window) == last);
    assert(log_window_layout(text, length, 0, NULL) == model_rows);
    check_drawn(&window);
    for (;;) {
        uint32_t top = window.top;
        log_window_scroll(&window, true);
        assert(window.top == (top > LOG_WINDOW_ROWS - 1 ? top - (LOG_WINDOW_ROWS - 1) : 0));
        check_drawn(&window);
        if (top == 0) break;
    }
    for (;;) {
        uint32_t top = window.top;
        log_window_scroll(&window, false);
        assert(window.top == (top + LOG_WINDOW_ROWS - 1 < last ? top + LOG_WINDOW_ROWS - 1 : last));
        check_drawn(&window);
        if (top == last) break;
    }
}

static void check_string(const char *text) {
    check_text(text, (uint32_t)strlen(text));
}

static void test_layout_cases(void) {
    static char text[4096];
    check_text("", 0);
    assert(model_rows == 0);
    check_string("abc");
    assert(model_rows == 1 && memcmp(model[0], "abc ", 4) == 0);
    check_string("abc\n");
    assert(model_rows == 1);                    /* a line feed at the end begins no row */
    check_string("\nabc\n\n\nx\n\n\n");
    assert(model_rows == 5 && model[0][0] == ' ' && model[1][0] == 'a' && model[4][0] == 'x');

    /* A full row: the next character begins the next row, and a line feed after a full
     * row leaves no empty row behind it. */
    memset(text, 'a', TEXT_COLUMNS);
    check_text(text, TEXT_COLUMNS);
    assert(model_rows == 1);
    memcpy(text + TEXT_COLUMNS, "\nb", 2);
    check_text(text, TEXT_COLUMNS + 2);
    assert(model_rows == 2 && model[0][TEXT_COLUMNS - 1] == 'a' && model[1][0] == 'b');
    memset(text, 'a', 2 * TEXT_COLUMNS + 1);
    check_text(text, TEXT_COLUMNS + 1);
    assert(model_rows == 2);
    check_text(text, 2 * TEXT_COLUMNS + 1);
    assert(model_rows == 3 && model[2][0] == 'a' && model[2][1] == ' ');

    /* A backspace steps back within its row and no further; what the shell echoes for
     * a character taken back ("\b \b") leaves nothing. */
    check_string("ab\b \bc");
    assert(memcmp(model[0], "ac ", 3) == 0);
    check_string("\b\bx\n\by");
    assert(model[0][0] == 'x' && model[1][0] == 'y' && model_rows == 2);
    check_string("abc\b\b\b\b\bX");
    assert(memcmp(model[0], "Xbc", 3) == 0);

    /* What is no printable character is shown as a question mark. */
    const char odd[] = {' ', '~', 0x1F, 0x7F, '\t', '\r', 0, (char)0x80, (char)0xFF, 'z'};
    check_text(odd, sizeof(odd));
    assert(memcmp(model[0], " ~???????z", 10) == 0);

    /* Who wrote a character is in its top bit, and shows as its colour: the kernel's
     * grey, a task's cyan. A task's line that reads like the kernel's is not in the
     * kernel's colour, and its line feed and backspace act as the kernel's do. */
    char mixed[96];
    unsigned mixed_length = 0;
    for (const char *c = "[BOOT] real\n"; *c; c++) mixed[mixed_length++] = *c;
    for (const char *c = "[BOOT] fake\nab\bc"; *c; c++) mixed[mixed_length++] = (char)(*c | EXO_CONSOLE_LOG_TASK);
    mixed[mixed_length++] = 'k';
    check_text(mixed, mixed_length);
    assert(model_rows == 3 && memcmp(model[0], "[BOOT] real ", 12) == 0 && memcmp(model[1], "[BOOT] fake ", 12) == 0 &&
           memcmp(model[2], "ack ", 4) == 0);
    struct log_window colours;
    log_window_set(&colours, mixed, mixed_length);
    log_window_draw(&colours, picture.cells);
    for (unsigned column = 0; column < 11; column++) {
        assert(picture.cells[column] >> 8 == LOG_WINDOW_INK);
        assert(picture.cells[TEXT_COLUMNS + column] >> 8 == LOG_TASK_INK);
        assert((char)picture.cells[column] == "[BOOT] real"[column] && (char)picture.cells[TEXT_COLUMNS + column] == "[BOOT] fake"[column]);
    }
    assert(picture.cells[2 * TEXT_COLUMNS] == (uint16_t)('a' | LOG_TASK_INK << 8));
    assert(picture.cells[2 * TEXT_COLUMNS + 1] == (uint16_t)('c' | LOG_TASK_INK << 8));
    assert(picture.cells[2 * TEXT_COLUMNS + 2] == (uint16_t)('k' | LOG_WINDOW_INK << 8));
    assert(LOG_WINDOW_INK != LOG_TASK_INK && LOG_TASK_INK != LOG_STATUS_INK);

    /* Rows about the window's height, where the top stops moving. */
    for (unsigned lines = LOG_WINDOW_ROWS - 2; lines <= 2 * LOG_WINDOW_ROWS + 2; lines++) {
        unsigned length = 0;
        for (unsigned line = 0; line < lines; line++)
            length += (unsigned)sprintf(text + length, "line %u of %u\n", line + 1, lines);
        check_text(text, length);
        assert(model_rows == lines);
    }
}

/* Texts of every kind of byte, with line feeds and backspaces as common as they are in
 * a console's text, short rows and rows that fill, written by the kernel and by tasks in
 * turns. */
static void test_layout_any_text(void) {
    static char text[16384];
    uint32_t seed = 12345;
    for (unsigned round = 0; round < 400; round++) {
        uint32_t length = 0, wanted = (seed = seed * 1664525U + 1013904223U) >> 18; /* up to 16383 */
        char task = 0;
        while (length < wanted) {
            uint32_t draw = (seed = seed * 1664525U + 1013904223U) >> 16;
            if (draw % 23 == 0) text[length++] = '\n';
            else if (draw % 41 == 0) text[length++] = '\b';
            else if (draw % 53 == 0) text[length++] = (char)(draw >> 8);         /* any byte */
            else text[length++] = (char)(' ' + draw % 95);
            if (draw % 29 == 0) task = task ? 0 : EXO_CONSOLE_LOG_TASK;         /* the other writer's turn */
            if (draw % 53 != 0) text[length - 1] = (char)((text[length - 1] & 0x7F) | task);
        }
        check_text(text, length);
    }
    /* The most rows the log's text can take: a row for each character. The status row
     * holds its largest numbers and all of its words. */
    memset(text, '\n', sizeof(text));
    text[sizeof(text) - 1] = 'x';
    struct log_window window;
    log_window_set(&window, text, sizeof(text));
    assert(window.rows == sizeof(text) && window.top == sizeof(text) - LOG_WINDOW_ROWS);
    guards_set();
    log_window_draw(&window, picture.cells);
    guards_check();
    assert(strcmp(status_text(), " Console log 16361-16384 of 16384  PgUp/PgDn scroll  Enter rereads  F10 back") == 0);
    assert(picture.cells[(LOG_WINDOW_ROWS - 1) * TEXT_COLUMNS] == (uint16_t)('x' | LOG_WINDOW_INK << 8));
}

/* The status row ends where the display's row ends, whatever is written into it. */
static void test_status_row_ends(void) {
    uint32_t column = TEXT_COLUMNS - 3;
    guards_set();
    uint16_t *last_row = picture.cells + CELLS - TEXT_COLUMNS;
    log_status_text(last_row, &column, "abcdef");
    assert(column == TEXT_COLUMNS && (char)last_row[TEXT_COLUMNS - 1] == 'c');
    log_status_text(last_row, &column, "g");
    column = TEXT_COLUMNS - 2;
    log_status_number(last_row, &column, 12345);
    assert(column == TEXT_COLUMNS && (char)last_row[TEXT_COLUMNS - 2] == '1' && (char)last_row[TEXT_COLUMNS - 1] == '2');
    log_status_number(last_row, &column, 7);
    assert(column == TEXT_COLUMNS);
    guards_check();
    column = 0;
    log_status_number(last_row, &column, 0);
    log_status_number(last_row, &column, 4294967295U);
    assert(column == 11 && (char)last_row[0] == '0' && (char)last_row[1] == '4' && (char)last_row[10] == '5');
}

/* A console is put on the display whole: every cell, and no more. */
static void test_show(void) {
    static uint16_t console[CELLS];
    for (unsigned i = 0; i < CELLS; i++) console[i] = (uint16_t)(i * 31 + 7);
    guards_set();
    console_show_cells(picture.cells, console);
    guards_check();
    assert(memcmp(picture.cells, console, sizeof(console)) == 0);
}

int main(void) {
    test_keys();
    test_layout_cases();
    test_layout_any_text();
    test_status_row_ends();
    test_show();
    puts("console switch tests passed");
    return 0;
}
