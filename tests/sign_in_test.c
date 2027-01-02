/* Host test of signing in: the account as it is read from a disk's superblock and what a
 * password is checked against (adapters/user/sdk/exo_account.h), and what the sign-in
 * console keeps and shows of somebody signing in (adapters/user/drivers/console_sign_in.h).
 *
 * It is given two filesystem images the image tool has just made, one with an account
 * (password "wawel", salt 00 01 .. 0f, the fewest iterations) and one without, so that
 * what the tool writes is what this code reads. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../adapters/user/drivers/console_sign_in.h"

#define SECOND 100U /* ticks in a second, on the clock of this test */
#define CELLS (TEXT_COLUMNS * TEXT_ROWS)

/* PBKDF2-HMAC-SHA-256 of "wawel" under the salt 00 01 .. 0f, 10,000 iterations, as
 * Python's hashlib makes it. */
static const uint8_t wawel_verifier[32] = {
    0x47, 0xc7, 0xe3, 0x0c, 0xef, 0x3d, 0x20, 0x3f, 0xbf, 0xac, 0x6f, 0x1d, 0x5d, 0x69, 0xf6, 0xee,
    0x42, 0xc8, 0xad, 0x49, 0xb0, 0xf8, 0xfe, 0x2b, 0x8a, 0x4b, 0x0d, 0x85, 0xe5, 0xcc, 0x1e, 0x66,
};

static struct exofs_superblock with_account, without_account;
static struct exo_account account, none;

static void read_superblock(const char *path, struct exofs_superblock *superblock) {
    FILE *image = fopen(path, "rb");
    assert(image && "the image the Makefile made for this test");
    assert(fread(superblock, sizeof(*superblock), 1, image) == 1);
    fclose(image);
    assert(exofs_validate_superblock(superblock));
}

static void seal(struct exofs_superblock *superblock) {
    superblock->checksum = exofs_compute_sb_checksum(superblock);
}

static bool all_zero(const void *bytes, size_t length) {
    for (size_t i = 0; i < length; i++) if (((const uint8_t *)bytes)[i]) return false;
    return true;
}

static void test_account_from_disk(void) {
    struct exo_account read;
    /* What the tool wrote: the salt and the count it was given, and hashlib's verifier. */
    memset(&read, 0xFF, sizeof(read));
    exo_account_from_superblock(&with_account, &read);
    for (unsigned i = 0; i < EXO_ACCOUNT_SALT_BYTES; i++) assert(read.salt[i] == i);
    assert(read.iterations == 10000 && memcmp(read.verifier, wawel_verifier, 32) == 0);
    assert(exo_account_present(&read));
    account = read;

    /* A disk made without an account: every byte of the account is zero. */
    memset(&read, 0xFF, sizeof(read));
    exo_account_from_superblock(&without_account, &read);
    assert(all_zero(read.salt, sizeof(read.salt)) && read.iterations == 0 && all_zero(read.verifier, sizeof(read.verifier)));
    assert(!exo_account_present(&read));
    none = read;

    /* A sector that is not a whole superblock gives no account, whatever lies
     * where the account would be: a byte changed anywhere, and the older format, which
     * has no such fields and checksums only its first 64 bytes. */
    struct exofs_superblock other = with_account;
    other.account_verifier[31] ^= 1;
    memset(&read, 0xFF, sizeof(read));
    exo_account_from_superblock(&other, &read);
    assert(all_zero(read.salt, sizeof(read.salt)) && read.iterations == 0 && all_zero(read.verifier, sizeof(read.verifier)));
    other = with_account;
    other.reserved[sizeof(other.reserved) - 1] ^= 0x80;
    exo_account_from_superblock(&other, &read);
    assert(!exo_account_present(&read));

    other = with_account;
    memcpy(other.magic, "EXOFS002", 8);
    other.version = EXOFS_V2_VERSION;
    other.block_size = SECTOR_SIZE;
    other.total_sectors = EXOFS_SECTORS;
    other.inode_count = EXOFS_OLD_MAX_FILES;
    other.data_start_sector = EXOFS_V2_DATA_LBA;
    seal(&other);
    assert(exofs_validate_superblock(&other) && "an older superblock that mounts");
    memset(&read, 0xFF, sizeof(read));
    exo_account_from_superblock(&other, &read);
    assert(all_zero(read.salt, sizeof(read.salt)) && read.iterations == 0 && all_zero(read.verifier, sizeof(read.verifier)));

    memcpy(other.magic, "EXOFS003", 8); /* which has them */
    other.version = EXOFS_V3_VERSION;
    other.data_start_sector = EXOFS_V3_DATA_LBA(1);
    seal(&other);
    exo_account_from_superblock(&other, &read);
    assert(memcmp(&read, &account, sizeof(read)) == 0);
}

static bool checks(const struct exo_account *against, const char *password) {
    return exo_account_check(against, (const uint8_t *)password, strlen(password));
}

static void test_account_check(void) {
    assert(checks(&account, "wawel"));
    assert(!checks(&account, "wawe") && !checks(&account, "wawel ") && !checks(&account, "Wawel") &&
           !checks(&account, "") && !checks(&account, "wawem"));
    /* The length is the caller's word, not a terminator's. (A zero byte at a password's
     * end would change nothing, by HMAC's own definition, which fills a short key with
     * them; the sign-in console takes no such byte for a password.) */
    assert(exo_account_check(&account, (const uint8_t *)"wawelXYZ", 5));
    assert(!exo_account_check(&account, (const uint8_t *)"wawelXYZ", 6));

    /* Every part of the account is part of the check. */
    struct exo_account other = account;
    other.salt[15] ^= 1;
    assert(!checks(&other, "wawel"));
    other = account;
    other.verifier[0] ^= 0x80;
    assert(!checks(&other, "wawel"));
    other = account;
    other.verifier[31] ^= 1;
    assert(!checks(&other, "wawel"));
    other = account;
    other.iterations++;
    assert(!checks(&other, "wawel"));

    /* How many iterations an account may ask for. With fewer than the fewest there is no
     * account, even where the verifier is right for that count; with more than the most
     * the console is not kept busy. */
    other = account;
    other.iterations = EXO_ACCOUNT_MIN_ITERATIONS - 1;
    exo_pbkdf2_sha256((const uint8_t *)"wawel", 5, other.salt, sizeof(other.salt), other.iterations, other.verifier);
    assert(!exo_account_present(&other) && !checks(&other, "wawel"));
    other.iterations = EXO_ACCOUNT_MIN_ITERATIONS;
    assert(exo_account_present(&other));
    other.iterations = EXO_ACCOUNT_MAX_ITERATIONS;
    assert(exo_account_present(&other));
    other.iterations = EXO_ACCOUNT_MAX_ITERATIONS + 1;
    assert(!exo_account_present(&other));
    other.iterations = 1;
    exo_pbkdf2_sha256((const uint8_t *)"wawel", 5, other.salt, sizeof(other.salt), 1, other.verifier);
    assert(!checks(&other, "wawel"));
    other.iterations = 0;
    assert(!exo_account_present(&other) && !checks(&other, "wawel") && !checks(&none, "wawel") && !checks(&none, ""));
    assert(EXO_ACCOUNT_MIN_ITERATIONS == 10000 && "NIST SP 800-63B's fewest");
}

/* The state between two guards that nothing may write. */
static struct { uint8_t before[64]; struct sign_in state; uint8_t after[64]; } held;
#define sign (held.state)

static void guards_set(void) {
    memset(held.before, 0xA5, sizeof(held.before));
    memset(held.after, 0xA5, sizeof(held.after));
}
static void guards_check(void) {
    for (unsigned i = 0; i < 64; i++) assert(held.before[i] == 0xA5 && held.after[i] == 0xA5);
}

static void type(const char *text) {
    for (; *text; text++) sign_in_type(&sign, *text);
}

static bool forgotten(void) {
    return sign.length == 0 && all_zero(sign.password, sizeof(sign.password));
}

static void test_wait(void) {
    assert(sign_in_wait_ticks(0, SECOND) == 0);
    uint64_t wanted = SECOND;
    for (uint32_t failures = 1; failures <= 7; failures++, wanted *= 2)
        assert(sign_in_wait_ticks(failures, SECOND) == wanted);
    assert(sign_in_wait_ticks(7, SECOND) == 64 * SECOND);
    assert(sign_in_wait_ticks(8, SECOND) == 64 * SECOND && sign_in_wait_ticks(9, SECOND) == 64 * SECOND &&
           sign_in_wait_ticks(1000, SECOND) == 64 * SECOND && sign_in_wait_ticks(UINT32_MAX, SECOND) == 64 * SECOND);
    assert(sign_in_wait_ticks(1, 1000) == 1000 && sign_in_wait_ticks(7, UINT32_MAX) == (uint64_t)UINT32_MAX << 6);
}

static void test_typing(void) {
    guards_set();
    memset(&sign, 0xFF, sizeof(sign));
    sign_in_begin(&sign);
    assert(!sign.signed_in && sign.notice == SIGN_IN_ASK && sign.failures == 0 && sign.not_before == 0 && forgotten());

    type("abc");
    assert(sign.length == 3 && memcmp(sign.password, "abc", 3) == 0);
    sign_in_erase(&sign);
    assert(sign.length == 2 && sign.password[2] == 0 && memcmp(sign.password, "ab", 2) == 0);
    sign_in_erase(&sign);
    sign_in_erase(&sign);
    assert(forgotten());
    sign_in_erase(&sign); /* nothing to take back */
    assert(forgotten());

    /* A password is as long as its room and no longer; what comes after is dropped. */
    for (unsigned i = 0; i < 200; i++) sign_in_type(&sign, (char)('!' + i % 90));
    assert(sign.length == SIGN_IN_PASSWORD_MAX && sign.length == sizeof(sign.password));
    for (unsigned i = 0; i < SIGN_IN_PASSWORD_MAX; i++) assert(sign.password[i] == (char)('!' + i));
    assert(sign.failures == 0 && sign.not_before == 0 && !sign.signed_in);
    sign_in_forget(&sign);
    assert(forgotten());

    /* Enter on an empty line is no attempt: nothing is counted and nothing said. */
    assert(!sign_in_enter(&sign, &account, 1000, SECOND));
    assert(sign.notice == SIGN_IN_ASK && sign.failures == 0 && sign.not_before == 0);
    guards_check();
}

static void test_attempts(void) {
    guards_set();
    sign_in_begin(&sign);
    sign_in_open(&sign, &account);
    assert(sign.notice == SIGN_IN_ASK);

    /* A wrong password: said, counted, forgotten, and none is read for a second. */
    type("wrong");
    assert(!sign_in_enter(&sign, &account, 1000, SECOND));
    assert(!sign.signed_in && sign.notice == SIGN_IN_WRONG && sign.failures == 1 && sign.not_before == 1100 && forgotten());

    /* The right one inside that second is refused unread: not signed in, not counted,
     * the time it must wait not moved, and how long is left said in whole seconds. */
    type("wawel");
    assert(!sign_in_enter(&sign, &account, 1099, SECOND));
    assert(!sign.signed_in && sign.notice == SIGN_IN_WAIT && sign.wait_seconds == 1 && sign.failures == 1 &&
           sign.not_before == 1100 && forgotten());
    type("wawel");
    assert(!sign_in_enter(&sign, &account, 1000, SECOND));
    assert(sign.notice == SIGN_IN_WAIT && sign.wait_seconds == 1 && sign.failures == 1 && sign.not_before == 1100);
    /* An empty line while waiting says nothing new. */
    sign.notice = SIGN_IN_ASK;
    assert(!sign_in_enter(&sign, &account, 1050, SECOND) && sign.notice == SIGN_IN_ASK);

    /* A second wrong one, when the second is up: two seconds now. */
    type("wrong");
    assert(!sign_in_enter(&sign, &account, 1100, SECOND));
    assert(sign.notice == SIGN_IN_WRONG && sign.failures == 2 && sign.not_before == 1300 && forgotten());
    type("x");
    assert(!sign_in_enter(&sign, &account, 1100, SECOND) && sign.wait_seconds == 2);
    type("x");
    assert(!sign_in_enter(&sign, &account, 1199, SECOND) && sign.wait_seconds == 2);
    type("x");
    assert(!sign_in_enter(&sign, &account, 1200, SECOND) && sign.wait_seconds == 1);
    type("x");
    assert(!sign_in_enter(&sign, &account, 1299, SECOND) && sign.wait_seconds == 1 && sign.failures == 2);

    /* Further wrong ones, each as soon as it is read: the wait doubles up to 64 seconds
     * and stays there. */
    uint64_t now = 1300;
    for (uint32_t failures = 3; failures <= 12; failures++) {
        type("still wrong");
        assert(!sign_in_enter(&sign, &account, now, SECOND));
        uint64_t wait = failures >= 7 ? 64 * SECOND : (uint64_t)SECOND << (failures - 1);
        assert(sign.notice == SIGN_IN_WRONG && sign.failures == failures && sign.not_before == now + wait && forgotten());
        type("wawel");
        assert(!sign_in_enter(&sign, &account, now + wait - 1, SECOND) && sign.notice == SIGN_IN_WAIT &&
               sign.wait_seconds == 1 && sign.failures == failures);
        type("wawel");
        assert(!sign_in_enter(&sign, &account, now, SECOND) && sign.wait_seconds == wait / SECOND);
        now += wait;
    }

    /* The right one when the wait is over: signed in, and the count begins again. */
    type("wawel");
    assert(sign_in_enter(&sign, &account, now, SECOND));
    assert(sign.signed_in && sign.notice == SIGN_IN_DONE && sign.failures == 0 && forgotten());
    /* Signed in, Enter changes nothing, whatever is in the line. */
    type("anything");
    assert(sign_in_enter(&sign, &account, now, SECOND) && sign.signed_in && sign.notice == SIGN_IN_DONE);
    sign_in_open(&sign, &account);
    assert(sign.notice == SIGN_IN_DONE && sign.signed_in && forgotten());

    /* Signing out: said, and the next one who opens the console is asked. */
    type("left over");
    sign_in_out(&sign);
    assert(!sign.signed_in && sign.notice == SIGN_IN_OUT && forgotten());
    sign_in_open(&sign, &account);
    assert(sign.notice == SIGN_IN_ASK && !sign.signed_in);
    /* After a right password the first wrong one waits a second again. */
    type("wrong");
    assert(!sign_in_enter(&sign, &account, now + 5, SECOND) && sign.failures == 1 && sign.not_before == now + 5 + SECOND);
    /* Leaving the console and opening it again forgets what was typed and keeps the wait. */
    type("half a pass");
    sign_in_open(&sign, &account);
    assert(forgotten() && sign.notice == SIGN_IN_ASK && sign.failures == 1 && sign.not_before == now + 5 + SECOND);
    type("wawel");
    assert(!sign_in_enter(&sign, &account, now + 6, SECOND) && sign.notice == SIGN_IN_WAIT);
    type("wawel");
    assert(sign_in_enter(&sign, &account, now + 5 + SECOND, SECOND));
    guards_check();
}

static void test_no_account(void) {
    guards_set();
    sign_in_begin(&sign);
    sign_in_open(&sign, &none);
    assert(sign.notice == SIGN_IN_NO_ACCOUNT && !sign.signed_in);
    /* Nothing signs in on a disk without an account: not an empty verifier's password,
     * nor any other. It is no wrong password either: nothing is counted. */
    const char *tries[] = {"wawel", "x", " "};
    for (unsigned i = 0; i < 3; i++) {
        type(tries[i]);
        assert(!sign_in_enter(&sign, &none, 500, SECOND));
        assert(!sign.signed_in && sign.notice == SIGN_IN_NO_ACCOUNT && sign.failures == 0 && sign.not_before == 0 && forgotten());
    }
    guards_check();
}

/* The picture, between two guards. */
static struct { uint16_t before[TEXT_COLUMNS]; uint16_t cells[CELLS]; uint16_t after[TEXT_COLUMNS]; } picture, other_picture;

static void draw(void) {
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) picture.before[i] = picture.after[i] = 0xDEAD;
    for (unsigned i = 0; i < CELLS; i++) picture.cells[i] = 0xFFFF; /* no cell this console draws */
    sign_in_draw(&sign, picture.cells);
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) assert(picture.before[i] == 0xDEAD && picture.after[i] == 0xDEAD);
    /* Every cell is written, in one of the console's three colours, with a character. */
    for (unsigned i = 0; i < CELLS; i++) {
        unsigned ink = picture.cells[i] >> 8, ch = picture.cells[i] & 0xFF;
        assert(ch >= 0x20 && ch <= 0x7E);
        assert(i / TEXT_COLUMNS == TEXT_ROWS - 1 ? ink == SIGN_IN_STATUS_INK : ink == SIGN_IN_INK || ink == SIGN_IN_TITLE_INK);
    }
}

/* A row as text, without the blanks at its end. */
static const char *row_text(unsigned row) {
    static char text[4][TEXT_COLUMNS + 1];
    static unsigned turn;
    char *out = text[turn++ % 4];
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) out[i] = (char)picture.cells[row * TEXT_COLUMNS + i];
    int end = TEXT_COLUMNS;
    while (end > 0 && out[end - 1] == ' ') end--;
    out[end] = '\0';
    return out;
}

static bool row_is(unsigned row, const char *text) {
    return strcmp(row_text(row), text) == 0;
}

/* Every row but the prompt's, the notice's and the status row is the same in every picture. */
static void check_fixed_rows(void) {
    for (unsigned row = 0; row < TEXT_ROWS - 1; row++) {
        if (row == SIGN_IN_PROMPT_ROW || row == SIGN_IN_NOTICE_ROW) continue;
        const char *wanted = row == SIGN_IN_TITLE_ROW ? "  Sign in" :
            row == SIGN_IN_WHY_ROW ? "  Only F11 shows this console, and no program can. Press F11 before you" :
            row == SIGN_IN_WHY_ROW + 1 ? "  type a password anywhere: what asks for one elsewhere is not the system." : "";
        assert(row_is(row, wanted));
    }
    assert(picture.cells[SIGN_IN_TITLE_ROW * TEXT_COLUMNS + 2] == (uint16_t)('S' | SIGN_IN_TITLE_INK << 8));
}

static void test_picture(void) {
    sign_in_begin(&sign);
    sign_in_open(&sign, &account);
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password:") && row_is(SIGN_IN_NOTICE_ROW, ""));
    assert(row_is(TEXT_ROWS - 1, " Sign-in  Enter checks  F10 back"));

    /* A star for each character typed, and nothing of the characters: two passwords of
     * one length make one picture. */
    type("Secret#9");
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password: ********"));
    assert(picture.cells[SIGN_IN_PROMPT_ROW * TEXT_COLUMNS + 12] == (uint16_t)('*' | SIGN_IN_TITLE_INK << 8));
    other_picture = picture;
    sign_in_forget(&sign);
    type("zzzzzzzz");
    draw();
    assert(memcmp(&picture, &other_picture, sizeof(picture)) == 0);
    sign_in_erase(&sign);
    draw();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password: *******"));
    /* The longest password's stars fit the row. */
    for (unsigned i = 0; i < 100; i++) sign_in_type(&sign, 'q');
    draw();
    assert(strlen(row_text(SIGN_IN_PROMPT_ROW)) == 12 + SIGN_IN_PASSWORD_MAX && 12 + SIGN_IN_PASSWORD_MAX < TEXT_COLUMNS);
    for (unsigned i = 0; i < SIGN_IN_PASSWORD_MAX; i++)
        assert((char)picture.cells[SIGN_IN_PROMPT_ROW * TEXT_COLUMNS + 12 + i] == '*');

    /* A wrong password, and one that came too soon, with how long is left. */
    assert(!sign_in_enter(&sign, &account, 1000, SECOND));
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password:") && row_is(SIGN_IN_NOTICE_ROW, "  That is not the password."));
    type("wawel");
    assert(!sign_in_enter(&sign, &account, 1001, SECOND));
    draw();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password:"));
    assert(row_is(SIGN_IN_NOTICE_ROW, "  Too soon after a wrong password: not read. Try again in 1 s."));
    sign.wait_seconds = 64;
    draw();
    assert(row_is(SIGN_IN_NOTICE_ROW, "  Too soon after a wrong password: not read. Try again in 64 s."));
    sign.wait_seconds = 4294967295U; /* nothing a number can be runs out of the row */
    draw();
    assert(row_is(SIGN_IN_NOTICE_ROW, "  Too soon after a wrong password: not read. Try again in 4294967295 s."));

    /* Signed in: no prompt, and the status row names the keys that now do something. */
    type("wawel");
    assert(sign_in_enter(&sign, &account, 1100, SECOND));
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Signed in. F12 shows the console log: the kernel's text grey, tasks' cyan."));
    assert(row_is(SIGN_IN_NOTICE_ROW, "") && row_is(TEXT_ROWS - 1, " Sign-in  F11 signs out  F12 console log  F10 back"));

    sign_in_out(&sign);
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  Password:") && row_is(SIGN_IN_NOTICE_ROW, "  Signed out."));
    assert(row_is(TEXT_ROWS - 1, " Sign-in  Enter checks  F10 back"));

    sign_in_open(&sign, &none);
    draw();
    check_fixed_rows();
    assert(row_is(SIGN_IN_PROMPT_ROW, "  This machine's disk was made without an account: nobody signs in."));
    assert(row_is(SIGN_IN_NOTICE_ROW, ""));
}

/* A text and a number end where the display's row ends, whatever is written. */
static void test_row_ends(void) {
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) picture.before[i] = picture.after[i] = 0xDEAD;
    for (unsigned i = 0; i < CELLS; i++) picture.cells[i] = 0xFFFF;
    unsigned last = TEXT_ROWS - 1;
    assert(sign_in_text(picture.cells, last, TEXT_COLUMNS - 3, "abcdef", SIGN_IN_INK) == TEXT_COLUMNS);
    assert(picture.cells[CELLS - 1] == (uint16_t)('c' | SIGN_IN_INK << 8) && picture.cells[CELLS - 4] == 0xFFFF);
    assert(sign_in_text(picture.cells, last, TEXT_COLUMNS, "g", SIGN_IN_INK) == TEXT_COLUMNS);
    assert(sign_in_number(picture.cells, last, TEXT_COLUMNS - 2, 12345, SIGN_IN_INK) == TEXT_COLUMNS);
    assert((char)picture.cells[CELLS - 2] == '1' && (char)picture.cells[CELLS - 1] == '2');
    assert(sign_in_number(picture.cells, last, TEXT_COLUMNS, 7, SIGN_IN_INK) == TEXT_COLUMNS);
    for (unsigned i = 0; i < TEXT_COLUMNS; i++) assert(picture.before[i] == 0xDEAD && picture.after[i] == 0xDEAD);
    assert(sign_in_number(picture.cells, 0, 0, 0, SIGN_IN_INK) == 1 && (char)picture.cells[0] == '0');
    assert(sign_in_text(picture.cells, 3, 5, "", SIGN_IN_INK) == 5 && picture.cells[3 * TEXT_COLUMNS + 5] == 0xFFFF);
}

int main(int argc, char **argv) {
    assert(argc == 3 && "an image with the account and one without");
    read_superblock(argv[1], &with_account);
    read_superblock(argv[2], &without_account);
    test_account_from_disk();
    test_account_check();
    test_wait();
    test_typing();
    test_attempts();
    test_no_account();
    test_picture();
    test_row_ends();
    puts("sign-in tests passed");
    return 0;
}
