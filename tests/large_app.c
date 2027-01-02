/* A program larger than the first ones could be (tests/large_qemu.py): an image of more than
 * a quarter of a megabyte, a stack of many pages, and a file of two hundred kilobytes,
 * written, read back, changed in its middle, cut and removed. */
#include "exo_file.h"
#include "exo_ns.h"

#define WORDS       32768U               /* of the table: 256 KiB */
#define CLEAR_BYTES (64U * 1024U)
#define STACK_PAGES 24U                  /* beside the first */
#define DEPTH       80U                  /* frames of a kilobyte and more */
#define FILE_NAME   "large.bin"
#define FILE_BYTES  200001U
#define CHANGED_AT  77777U
#define CHANGED     10000U
#define CUT_AT      12345U

/* A table whose every word is another, so that a page that is missing, or in another's
 * place, shows. */
#define WORD(i)    (((i) + 1ULL) * 0x9E3779B97F4A7C15ULL)
#define ROW8(i)    WORD(i), WORD((i) + 1), WORD((i) + 2), WORD((i) + 3), WORD((i) + 4), WORD((i) + 5), WORD((i) + 6), WORD((i) + 7)
#define ROW64(i)   ROW8(i), ROW8((i) + 8), ROW8((i) + 16), ROW8((i) + 24), ROW8((i) + 32), ROW8((i) + 40), ROW8((i) + 48), ROW8((i) + 56)
#define ROW512(i)  ROW64(i), ROW64((i) + 64), ROW64((i) + 128), ROW64((i) + 192), ROW64((i) + 256), ROW64((i) + 320), ROW64((i) + 384), ROW64((i) + 448)
#define ROW4K(i)   ROW512(i), ROW512((i) + 512), ROW512((i) + 1024), ROW512((i) + 1536), ROW512((i) + 2048), ROW512((i) + 2560), ROW512((i) + 3072), ROW512((i) + 3584)
static const uint64_t table[WORDS] = {ROW4K(0), ROW4K(4096), ROW4K(8192), ROW4K(12288),
                                      ROW4K(16384), ROW4K(20480), ROW4K(24576), ROW4K(28672)};
static uint8_t clear[CLEAR_BYTES];
static _Alignas(ARCH_PAGE_SIZE) uint8_t page[ARCH_PAGE_SIZE];
static uint8_t piece[5000];

static __attribute__((noreturn)) void fail(const char *why) {
    char line[96] = "[LARGE TEST] FAIL: ";
    size_t at = exo_strlen(line);
    while (*why && at < sizeof(line) - 2) line[at++] = *why++;
    line[at++] = '\n';
    line[at] = '\0';
    sys_print(line);
    sys_exit(1);
}

static void check_image(void) {
    for (uint32_t i = 0; i < WORDS; i++)
        if (((const volatile uint64_t *)table)[i] != WORD(i)) fail("a word of the table is wrong");
    for (uint32_t i = 0; i < CLEAR_BYTES; i++) {
        if (((volatile uint8_t *)clear)[i]) fail("memory that is to be clear is not");
        clear[i] = (uint8_t)(i + 1);
    }
    for (uint32_t i = 0; i < CLEAR_BYTES; i++)
        if (((volatile uint8_t *)clear)[i] != (uint8_t)(i + 1)) fail("a page of data is not the program's own");
}

static __attribute__((noinline)) uint64_t descend(uint32_t depth) {
    volatile uint64_t frame[128];
    for (uint32_t i = 0; i < 128; i++) frame[i] = WORD(depth * 128 + i);
    uint64_t sum = depth ? descend(depth - 1) : 0;
    for (uint32_t i = 0; i < 128; i++) {
        if (frame[i] != WORD(depth * 128 + i)) fail("the stack did not keep what was on it");
        sum += frame[i];
    }
    return sum;
}

/* What the file has at `at`: the table's bytes, and after the change others in its middle. */
static uint8_t expected(uint32_t at, bool changed) {
    bool other = changed && at >= CHANGED_AT && at < CHANGED_AT + CHANGED;
    return ((const uint8_t *)table)[other ? at - CHANGED_AT + 3 : at];
}

static void check_file(exo_task_t fs, uint32_t size, bool changed) {
    struct exo_file file = {.fs = fs, .scratch = USER_SCRATCH_VADDR, .name = FILE_NAME, .page = page};
    if (!exo_file_open(&file) || file.size != size) fail("the file has another size");
    for (uint32_t at = 0; at < size;) {
        uint32_t length = size - at < sizeof(piece) ? size - at : (uint32_t)sizeof(piece);
        if (!exo_file_read(&file, at, piece, length)) fail("the file cannot be read");
        for (uint32_t i = 0; i < length; i++)
            if (piece[i] != expected(at + i, changed)) fail("the file has other bytes");
        at += length;
    }
    /* And from its end to its beginning, a few bytes here and there. */
    for (uint32_t at = size - 9; at > 9001; at -= 9001) {
        if (!exo_file_read(&file, at, piece, 9)) fail("the file cannot be read backwards");
        for (uint32_t i = 0; i < 9; i++)
            if (piece[i] != expected(at + i, changed)) fail("the file has other bytes read backwards");
    }
    if (exo_file_read(&file, size - 1, piece, 2)) fail("the file goes on behind its end");
}

static void check_files(exo_task_t fs) {
    const uint8_t *bytes = (const uint8_t *)table;
    if (!exo_file_write(fs, USER_SCRATCH_VADDR, FILE_NAME, FS_OP_WRITE_END, 0, bytes, FILE_BYTES))
        fail("the file cannot be written");
    check_file(fs, FILE_BYTES, false);
    if (!exo_file_write(fs, USER_SCRATCH_VADDR, FILE_NAME, FS_OP_WRITE, CHANGED_AT, bytes + 3, CHANGED))
        fail("the file cannot be changed");
    check_file(fs, FILE_BYTES, true);
    if (exo_file_write(fs, USER_SCRATCH_VADDR, FILE_NAME, FS_OP_WRITE, FILE_BYTES + 1, bytes, 1))
        fail("a write left a gap behind the end");
    if (!exo_file_write(fs, USER_SCRATCH_VADDR, FILE_NAME, FS_OP_WRITE_END, CUT_AT, NULL, 0))
        fail("the file cannot be cut");
    check_file(fs, CUT_AT, false);
    if (exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_RM, FILE_NAME, 0, 0, NULL, NULL, 0, NULL, NULL) != 0)
        fail("the file cannot be removed");
    struct exo_file gone = {.fs = fs, .scratch = USER_SCRATCH_VADDR, .name = FILE_NAME, .page = page};
    if (exo_file_open(&gone)) fail("the file is there after it was removed");
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) sys_exit(1);
    exo_task_t ns = *(const exo_task_t *)USER_SCRATCH_VADDR; /* the shell's boot frame begins with the name service */
    sys_cap_revoke(boot);

    check_image();
    if (!exo_stack_grow(STACK_PAGES)) fail("no room for its stack");
    uint64_t sum = 0;
    for (uint32_t i = 0; i < (DEPTH + 1) * 128; i++) sum += WORD(i);
    if (descend(DEPTH) != sum) fail("the stack gave another sum");
    exo_task_t fs = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "exofs");
    if (!fs) fail("there is no filesystem service");
    check_files(fs);
    sys_print("[LARGE TEST] PASS: an image of 320 KiB, a stack of 25 pages, a file of 200001 bytes\n");
    sys_exit(0);
}
