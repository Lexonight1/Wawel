/* For host tests that need a device tree: build one token by token. Include this after
 * the reader (adapters/arch/arch_common/fdt.c or fdt.h plus its token values).
 *
 *     fdt_build_start();
 *     begin(""); prop_cells("#address-cells", (uint32_t[]){2}, 1); ... end();
 *     reserve(0x80000000, 0x40000);
 *     finish();            the tree is in `blob`
 */
#ifndef FDT_BUILDER_H
#define FDT_BUILDER_H

#include <stdint.h>
#include <string.h>

/* The structure block and the strings block grow apart and are joined behind a header
 * and a memory reservation block by finish(). */
static uint8_t structs[2048], strings[512], blob[4096];
static uint32_t structs_len, strings_len;
static uint64_t reservations[4][2];
static uint32_t reservation_count;

static void fdt_build_start(void) { structs_len = strings_len = reservation_count = 0; }
static void put32(uint8_t *at, uint32_t value) {
    at[0] = (uint8_t)(value >> 24); at[1] = (uint8_t)(value >> 16);
    at[2] = (uint8_t)(value >> 8);  at[3] = (uint8_t)value;
}
static void emit(uint32_t value) { put32(structs + structs_len, value); structs_len += 4; }
static void emit_bytes(const void *bytes, uint32_t len) {
    memcpy(structs + structs_len, bytes, len);
    structs_len = (structs_len + len + 3) & ~3U;
}
static void begin(const char *name) { emit(FDT_BEGIN_NODE); emit_bytes(name, (uint32_t)strlen(name) + 1); }
static void end(void) { emit(FDT_END_NODE); }
static void prop(const char *name, const void *value, uint32_t len) {
    emit(FDT_PROP); emit(len); emit(strings_len);
    emit_bytes(value, len);
    strcpy((char *)strings + strings_len, name);
    strings_len += (uint32_t)strlen(name) + 1;
}
static void prop_cells(const char *name, const uint32_t *cells, uint32_t count) {
    uint8_t value[32];
    for (uint32_t i = 0; i < count; i++) put32(value + 4 * i, cells[i]);
    prop(name, value, 4 * count);
}
/* An entry of the memory reservation block. */
static void reserve(uint64_t base, uint64_t len) {
    reservations[reservation_count][0] = base;
    reservations[reservation_count++][1] = len;
}

enum { FDT_BUILD_RESERVATIONS = 40, /* straight after the header */
       FDT_BUILD_STRUCTS = FDT_BUILD_RESERVATIONS + 5 * 16 };

static void finish(void) {
    emit(FDT_END);
    memset(blob, 0, sizeof(blob));
    uint32_t strings_at = FDT_BUILD_STRUCTS + structs_len, size = strings_at + strings_len;
    const uint32_t header[] = {FDT_MAGIC, size, FDT_BUILD_STRUCTS, strings_at,
                               FDT_BUILD_RESERVATIONS, FDT_VERSION, 16, 0, strings_len, structs_len};
    for (unsigned i = 0; i < 10; i++) put32(blob + 4 * i, header[i]);
    /* Each reservation is an (address, size) pair of 64-bit numbers; a pair of zeroes ends them. */
    for (uint32_t i = 0; i < reservation_count; i++) {
        uint8_t *entry = blob + FDT_BUILD_RESERVATIONS + 16 * i;
        put32(entry, (uint32_t)(reservations[i][0] >> 32));     put32(entry + 4, (uint32_t)reservations[i][0]);
        put32(entry + 8, (uint32_t)(reservations[i][1] >> 32)); put32(entry + 12, (uint32_t)reservations[i][1]);
    }
    memcpy(blob + FDT_BUILD_STRUCTS, structs, structs_len);
    memcpy(blob + strings_at, strings, strings_len);
}

#endif
