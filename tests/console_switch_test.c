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

/* Every key on each console: named, and then counted, so that no byte does anything
 * that is not written here. */
static void test_keys(void) {
    assert(console_key_action(CONSOLE_SHELL, (char)CONSOLE_KEY_F12) == CONSOLE_OPEN_LOG);
    assert(console_key_action(CONSOLE_SHELL, (char)CONSOLE_KEY_F10) == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_SHELL, (char)CONSOLE_KEY_F11) == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_SHELL, (char)CONSOLE_KEY_PAGE_UP) == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_SHELL, (char)CONSOLE_KEY_PAGE_DOWN) == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_SHELL, 'r') == CONSOLE_TYPE);
    assert(console_key_action(CONSOLE_SHELL, '\n') == CONSOLE_TYPE);
    assert(console_key_action(CONSOLE_SHELL, '\b') == CONSOLE_TYPE);

    assert(console_key_action(CONSOLE_LOG, (char)CONSOLE_KEY_F12) == CONSOLE_CLOSE_LOG);
    assert(console_key_action(CONSOLE_LOG, (char)CONSOLE_KEY_F10) == CONSOLE_CLOSE_LOG);
    assert(console_key_action(CONSOLE_LOG, (char)CONSOLE_KEY_F11) == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_LOG, (char)CONSOLE_KEY_PAGE_UP) == CONSOLE_SCROLL_UP);
    assert(console_key_action(CONSOLE_LOG, (char)CONSOLE_KEY_PAGE_DOWN) == CONSOLE_SCROLL_DOWN);
    assert(console_key_action(CONSOLE_LOG, '\n') == CONSOLE_READ_LOG);
    assert(console_key_action(CONSOLE_LOG, 'r') == CONSOLE_READ_LOG);
    assert(console_key_action(CONSOLE_LOG, 'R') == CONSOLE_DROP);
    assert(console_key_action(CONSOLE_LOG, 'l') == CONSOLE_DROP);

    unsigned shell[CONSOLE_CLOSE_LOG + 1] = {0}, log[CONSOLE_CLOSE_LOG + 1] = {0};
    for (unsigned byte = 0; byte < 256; byte++) {
        enum console_action at_shell = console_key_action(CONSOLE_SHELL, (char)byte);
        enum console_action at_log = console_key_action(CONSOLE_LOG, (char)byte);
        shell[at_shell]++;
        log[at_log]++;
        /* A character is typed to the shell, and a key never is. */
        assert((at_shell == CONSOLE_TYPE) == (byte < 0x80));
    }
    assert(shell[CONSOLE_TYPE] == 128 && shell[CONSOLE_OPEN_LOG] == 1 && shell[CONSOLE_DROP] == 127);
    assert(log[CONSOLE_TYPE] == 0 && log[CONSOLE_OPEN_LOG] == 0 && log[CONSOLE_CLOSE_LOG] == 2 &&
           log[CONSOLE_READ_LOG] == 2 && log[CONSOLE_SCROLL_UP] == 1 && log[CONSOLE_SCROLL_DOWN] == 1 &&
           log[CONSOLE_DROP] == 250);
}

/* The test's own layout: every row the text takes, as a terminal would show it. */
#define MODEL_ROWS 2048
static char model[MODEL_ROWS][TEXT_COLUMNS];
static uint32_t model_rows;

static void model_lay_out(const char *text, uint32_t length) {
    uint32_t row = 0, column = 0;
    memset(model, ' ', sizeof(model));
    model_rows = 0;
    for (uint32_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char)text[i];
        if (byte == '\n') { row++; column = 0; continue; }
        if (byte == '\b') { column -= column > 0; continue; }
        if (column == TEXT_COLUMNS) { row++; column = 0; }
        assert(row < MODEL_ROWS);
        model[row][column++] = byte >= 0x20 && byte <= 0x7E ? (char)byte : '?';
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
        bool text = i / TEXT_COLUMNS < LOG_WINDOW_ROWS && row < model_rows && model[row][i % TEXT_COLUMNS] != ' ';
        assert(text ? picture.cells[i] == (uint16_t)((uint8_t)model[row][i % TEXT_COLUMNS] | LOG_WINDOW_INK << 8)
                    : picture.cells[i] == 0xFFFF || picture.cells[i] == BLANK);
        assert(i < TEXT_COLUMNS * LOG_WINDOW_ROWS || picture.cells[i] == 0xFFFF);
    }

    guards_set();
    log_window_draw(window, picture.cells);
    guards_check();
    assert(window->rows == model_rows);
    for (uint32_t row = 0; row < LOG_WINDOW_ROWS; row++) {
        for (uint32_t column = 0; column < TEXT_COLUMNS; column++) {
            char wanted = window->top + row < model_rows ? model[window->top + row][column] : ' ';
            assert(picture.cells[row * TEXT_COLUMNS + column] == (uint16_t)((uint8_t)wanted | LOG_WINDOW_INK << 8));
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
 * a console's text, short rows and rows that fill. */
static void test_layout_any_text(void) {
    static char text[16384];
    uint32_t seed = 12345;
    for (unsigned round = 0; round < 400; round++) {
        uint32_t length = 0, wanted = (seed = seed * 1664525U + 1013904223U) >> 18; /* up to 16383 */
        while (length < wanted) {
            uint32_t draw = (seed = seed * 1664525U + 1013904223U) >> 16;
            if (draw % 23 == 0) text[length++] = '\n';
            else if (draw % 41 == 0) text[length++] = '\b';
            else if (draw % 53 == 0) text[length++] = (char)(draw >> 8);         /* any byte */
            else text[length++] = (char)(' ' + draw % 95);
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
