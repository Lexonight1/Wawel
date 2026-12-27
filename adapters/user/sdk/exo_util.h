#ifndef _LIBOS_EXO_UTIL_H_
#define _LIBOS_EXO_UTIL_H_

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "user/sdk/exo_user.h"

static inline size_t exo_strlen(const char *s) {
    size_t len = 0;
    while (s[len] != '\0') len++;
    return len;
}

static inline bool exo_streq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a++ != *b++) return false;
    }
    return *a == *b;
}

static inline bool exo_starts_with(const char *str, const char *prefix) {
    while (*prefix) {
        if (*str++ != *prefix++) return false;
    }
    return true;
}

static inline void exo_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static inline void exo_memset(void *dst, uint8_t val, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = val;
}

static inline void exo_format_uint(uint64_t val, char out[24]) {
    char tmp[24];
    int idx = 0;
    if (val == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (val > 0 && idx < 23) {
        tmp[idx++] = (char)('0' + (val % 10));
        val /= 10;
    }
    int pos = 0;
    while (idx > 0) out[pos++] = tmp[--idx];
    out[pos] = '\0';
}

static inline void exo_format_hex(uint64_t val, char out[19]) {
    static const char hex[] = "0123456789ABCDEF";
    out[0] = '0';
    out[1] = 'x';
    for (int i = 0; i < 16; i++) {
        out[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xF];
    }
    out[18] = '\0';
}

static inline void exo_print_uint(uint64_t val) {
    char buf[24];
    exo_format_uint(val, buf);
    sys_print(buf);
}

#endif /* !_LIBOS_EXO_UTIL_H_ */
