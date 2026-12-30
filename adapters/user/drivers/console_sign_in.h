#ifndef _ADAPTERS_USER_DRIVERS_CONSOLE_SIGN_IN_H_
#define _ADAPTERS_USER_DRIVERS_CONSOLE_SIGN_IN_H_

#include <stdbool.h>
#include <stdint.h>
#include "exo_account.h"
#include "text_cells.h"

/* The sign-in console: what the console task (console_task.c) keeps of somebody signing
 * in, and the picture it shows for it. Only the console task draws this console, and
 * only F11 brings it up, a key no program is ever given; so a password typed after F11
 * is typed to the system. A program can make the shell show the words "Password:", and
 * cannot make this console appear.
 *
 * A password is held only while it is typed, and wiped when it has been checked or the
 * console is left. Who has signed in is the machine's operator: there is one account
 * (exo_account.h). What signing in opens is the console task's to say; here it is one
 * flag.
 *
 * After a wrong password the next one is not looked at until some time has passed, twice
 * as long after each further one. Nothing waits for that time: a password that comes too
 * soon is refused unread, by the clock, and the console says how long is left. */

#define SIGN_IN_PASSWORD_MAX 63U
/* Ticks before a password is looked at again after `failures` wrong ones in a row: one
 * second, then two, four, and so on up to 64. `second` is how many ticks one is. */
static inline uint64_t sign_in_wait_ticks(uint32_t failures, uint32_t second) {
    uint32_t doublings = failures > 7 ? 6 : failures - 1;
    return failures ? (uint64_t)second << doublings : 0;
}

enum sign_in_notice {
    SIGN_IN_ASK,        /* nothing to say: a password is asked for */
    SIGN_IN_WRONG,      /* the last one was not the account's */
    SIGN_IN_WAIT,       /* the last one came too soon after a wrong one, and was not read */
    SIGN_IN_NO_ACCOUNT, /* this machine's disk has no account: nobody signs in */
    SIGN_IN_DONE,       /* somebody has signed in */
    SIGN_IN_OUT,        /* somebody has just signed out */
};

struct sign_in {
    bool signed_in;
    enum sign_in_notice notice;
    uint32_t length;                     /* of the password typed so far */
    char password[SIGN_IN_PASSWORD_MAX];
    uint32_t failures;                   /* wrong passwords in a row */
    uint64_t not_before;                 /* the tick before which none is looked at */
    uint32_t wait_seconds;               /* for SIGN_IN_WAIT: how long was left, rounded up */
};

/* What was typed is forgotten, each byte of it. */
static inline void sign_in_forget(struct sign_in *state) {
    for (uint32_t i = 0; i < SIGN_IN_PASSWORD_MAX; i++) ((volatile char *)state->password)[i] = 0;
    state->length = 0;
}

static inline void sign_in_begin(struct sign_in *state) {
    state->signed_in = false;
    state->notice = SIGN_IN_ASK;
    state->failures = 0;
    state->not_before = 0;
    state->wait_seconds = 0;
    sign_in_forget(state);
}

/* The console is brought up: it asks, or says why it does not. */
static inline void sign_in_open(struct sign_in *state, const struct exo_account *account) {
    sign_in_forget(state);
    state->notice = state->signed_in ? SIGN_IN_DONE :
                    exo_account_present(account) ? SIGN_IN_ASK : SIGN_IN_NO_ACCOUNT;
}

static inline void sign_in_type(struct sign_in *state, char ch) {
    if (state->length < SIGN_IN_PASSWORD_MAX) state->password[state->length++] = ch;
}

static inline void sign_in_erase(struct sign_in *state) {
    if (state->length) ((volatile char *)state->password)[--state->length] = 0;
}

/* Enter: the password typed is checked against the account, at tick `now` of a clock that
 * ticks `second` times a second. True if somebody is signed in afterwards. An empty line
 * is no attempt. */
static inline bool sign_in_enter(struct sign_in *state, const struct exo_account *account,
                                 uint64_t now, uint32_t second) {
    if (state->signed_in || !state->length) return state->signed_in;
    if (!exo_account_present(account)) {
        state->notice = SIGN_IN_NO_ACCOUNT;
    } else if (now < state->not_before) {
        /* Too soon: not read, and not counted. */
        state->notice = SIGN_IN_WAIT;
        state->wait_seconds = (uint32_t)((state->not_before - now + second - 1) / second);
    } else if (exo_account_check(account, (const uint8_t *)state->password, state->length)) {
        state->signed_in = true;
        state->failures = 0;
        state->notice = SIGN_IN_DONE;
    } else {
        state->failures++;
        state->not_before = now + sign_in_wait_ticks(state->failures, second);
        state->notice = SIGN_IN_WRONG;
    }
    sign_in_forget(state);
    return state->signed_in;
}

static inline void sign_in_out(struct sign_in *state) {
    state->signed_in = false;
    state->notice = SIGN_IN_OUT;
    sign_in_forget(state);
}

/* The picture. */
#define SIGN_IN_INK        0x07U /* light grey on black */
#define SIGN_IN_TITLE_INK  0x0FU /* white on black */
#define SIGN_IN_STATUS_INK 0x70U /* black on light grey */
enum { SIGN_IN_TITLE_ROW = 2, SIGN_IN_WHY_ROW = 4, SIGN_IN_PROMPT_ROW = 8, SIGN_IN_NOTICE_ROW = 10 };
#define SIGN_IN_PROMPT "Password: "
_Static_assert(2 + sizeof(SIGN_IN_PROMPT) - 1 + SIGN_IN_PASSWORD_MAX <= TEXT_COLUMNS,
               "a star for each character of the longest password fits the prompt's row");

static inline uint32_t sign_in_text(uint16_t *cells, uint32_t row, uint32_t column, const char *text, uint16_t ink) {
    for (; *text && column < TEXT_COLUMNS; text++)
        cells[row * TEXT_COLUMNS + column++] = (uint16_t)((uint8_t)*text | ink << 8);
    return column;
}

static inline uint32_t sign_in_number(uint16_t *cells, uint32_t row, uint32_t column, uint32_t number, uint16_t ink) {
    char digits[11];
    unsigned count = 0;
    do digits[count++] = (char)('0' + number % 10); while (number /= 10);
    while (count && column < TEXT_COLUMNS)
        cells[row * TEXT_COLUMNS + column++] = (uint16_t)((uint8_t)digits[--count] | ink << 8);
    return column;
}

/* Draw the console into its picture: every cell of it is written. A star stands for each
 * character typed; the password itself is never drawn. */
static inline void sign_in_draw(const struct sign_in *state, uint16_t *cells) {
    for (uint32_t i = 0; i < TEXT_COLUMNS * TEXT_ROWS; i++) cells[i] = (uint16_t)(' ' | SIGN_IN_INK << 8);
    sign_in_text(cells, SIGN_IN_TITLE_ROW, 2, "Sign in", SIGN_IN_TITLE_INK);
    sign_in_text(cells, SIGN_IN_WHY_ROW, 2, "Only F11 shows this console, and no program can. Press F11 before you",
                 SIGN_IN_INK);
    sign_in_text(cells, SIGN_IN_WHY_ROW + 1, 2, "type a password anywhere: what asks for one elsewhere is not the system.",
                 SIGN_IN_INK);

    uint32_t column;
    switch (state->notice) {
    case SIGN_IN_NO_ACCOUNT:
        sign_in_text(cells, SIGN_IN_PROMPT_ROW, 2, "This machine's disk was made without an account: nobody signs in.",
                     SIGN_IN_INK);
        break;
    case SIGN_IN_DONE:
        sign_in_text(cells, SIGN_IN_PROMPT_ROW, 2, "Signed in. F12 shows the console log: the kernel's text grey, tasks' cyan.",
                     SIGN_IN_INK);
        break;
    default:
        column = sign_in_text(cells, SIGN_IN_PROMPT_ROW, 2, SIGN_IN_PROMPT, SIGN_IN_INK);
        for (uint32_t i = 0; i < state->length; i++)
            cells[SIGN_IN_PROMPT_ROW * TEXT_COLUMNS + column++] = (uint16_t)('*' | SIGN_IN_TITLE_INK << 8);
        break;
    }
    if (state->notice == SIGN_IN_WRONG) {
        sign_in_text(cells, SIGN_IN_NOTICE_ROW, 2, "That is not the password.", SIGN_IN_INK);
    } else if (state->notice == SIGN_IN_WAIT) {
        column = sign_in_text(cells, SIGN_IN_NOTICE_ROW, 2, "Too soon after a wrong password: not read. Try again in ", SIGN_IN_INK);
        column = sign_in_number(cells, SIGN_IN_NOTICE_ROW, column, state->wait_seconds, SIGN_IN_INK);
        sign_in_text(cells, SIGN_IN_NOTICE_ROW, column, " s.", SIGN_IN_INK);
    } else if (state->notice == SIGN_IN_OUT) {
        sign_in_text(cells, SIGN_IN_NOTICE_ROW, 2, "Signed out.", SIGN_IN_INK);
    }

    uint16_t *status = cells + TEXT_COLUMNS * (TEXT_ROWS - 1);
    for (uint32_t i = 0; i < TEXT_COLUMNS; i++) status[i] = (uint16_t)(' ' | SIGN_IN_STATUS_INK << 8);
    sign_in_text(cells, TEXT_ROWS - 1, 0,
                 state->signed_in ? " Sign-in  F11 signs out  F12 console log  F10 back"
                                  : " Sign-in  Enter checks  F10 back",
                 SIGN_IN_STATUS_INK);
}

#endif /* !_ADAPTERS_USER_DRIVERS_CONSOLE_SIGN_IN_H_ */
