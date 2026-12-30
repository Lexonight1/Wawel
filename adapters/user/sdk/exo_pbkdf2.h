#ifndef _ADAPTERS_USER_SDK_EXO_PBKDF2_H_
#define _ADAPTERS_USER_SDK_EXO_PBKDF2_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What a password is checked with: PBKDF2 with HMAC-SHA-256, one block of it (RFC 8018,
 * section 5.2; HMAC is RFC 2104; SHA-256 is FIPS 180-4), written from those three and
 * checked against RFC 7914's vectors, section 11. A verifier made this way costs
 * `iterations` times two hashes to try a guess against, which is the point of it: the
 * hash the kernel has (SipHash) is made to be fast and gives 64 bits.
 *
 * Every function here works on memory the caller gives it and keeps nothing: the task
 * that signs a user in is a built-in one, which has no writable memory of its own but
 * its stack, and may call no function the compiler would add for it. So nothing here
 * copies or clears a structure in one go; each loop moves a byte or a word. */

#define EXO_SHA256_BYTES 32
#define EXO_SHA256_BLOCK 64

struct exo_sha256 {
    uint32_t state[8];
    uint64_t length;                  /* bytes taken so far */
    uint8_t  block[EXO_SHA256_BLOCK]; /* those of them not yet hashed */
};

static inline uint32_t exo_sha256_rotate(uint32_t word, unsigned by) {
    return word >> by | word << (32 - by);
}

/* One 64-byte block into the state (FIPS 180-4, 6.2.2). */
static inline void exo_sha256_block(uint32_t state[8], const uint8_t block[EXO_SHA256_BLOCK]) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t w[64], v[8];
    for (unsigned i = 0; i < 16; i++)
        w[i] = (uint32_t)block[4 * i] << 24 | (uint32_t)block[4 * i + 1] << 16 |
               (uint32_t)block[4 * i + 2] << 8 | block[4 * i + 3];
    for (unsigned i = 16; i < 64; i++) {
        uint32_t s0 = exo_sha256_rotate(w[i - 15], 7) ^ exo_sha256_rotate(w[i - 15], 18) ^ w[i - 15] >> 3;
        uint32_t s1 = exo_sha256_rotate(w[i - 2], 17) ^ exo_sha256_rotate(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (unsigned i = 0; i < 8; i++) v[i] = state[i];
    for (unsigned i = 0; i < 64; i++) {
        uint32_t s1 = exo_sha256_rotate(v[4], 6) ^ exo_sha256_rotate(v[4], 11) ^ exo_sha256_rotate(v[4], 25);
        uint32_t t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        uint32_t s0 = exo_sha256_rotate(v[0], 2) ^ exo_sha256_rotate(v[0], 13) ^ exo_sha256_rotate(v[0], 22);
        uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (unsigned j = 7; j > 0; j--) v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (unsigned i = 0; i < 8; i++) state[i] += v[i];
}

static inline void exo_sha256_begin(struct exo_sha256 *hash) {
    static const uint32_t first[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (unsigned i = 0; i < 8; i++) hash->state[i] = first[i];
    hash->length = 0;
}

static inline void exo_sha256_add(struct exo_sha256 *hash, const uint8_t *bytes, size_t count) {
    for (size_t i = 0; i < count; i++) {
        hash->block[hash->length++ % EXO_SHA256_BLOCK] = bytes[i];
        if (hash->length % EXO_SHA256_BLOCK == 0) exo_sha256_block(hash->state, hash->block);
    }
}

/* The hash of everything added: a 1 bit, zeroes, and the length in bits, as its last
 * eight bytes, close the last block (5.1.1). */
static inline void exo_sha256_end(struct exo_sha256 *hash, uint8_t out[EXO_SHA256_BYTES]) {
    uint64_t bits = hash->length * 8;
    uint8_t byte = 0x80;
    exo_sha256_add(hash, &byte, 1);
    byte = 0;
    while (hash->length % EXO_SHA256_BLOCK != EXO_SHA256_BLOCK - 8) exo_sha256_add(hash, &byte, 1);
    for (int shift = 56; shift >= 0; shift -= 8) {
        byte = (uint8_t)(bits >> shift);
        exo_sha256_add(hash, &byte, 1);
    }
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) out[i] = (uint8_t)(hash->state[i / 4] >> (24 - 8 * (i % 4)));
}

/* HMAC-SHA-256 with one key, begun once and used for many messages: the two hashes a
 * key opens, of the key under each pad (RFC 2104, section 2). A key longer than a block
 * is hashed first. */
struct exo_hmac_sha256 {
    struct exo_sha256 inner, outer;
};

static inline void exo_hmac_sha256_key(struct exo_hmac_sha256 *mac, const uint8_t *key, size_t length) {
    uint8_t block[EXO_SHA256_BLOCK], digest[EXO_SHA256_BYTES];
    if (length > EXO_SHA256_BLOCK) {
        exo_sha256_begin(&mac->inner);
        exo_sha256_add(&mac->inner, key, length);
        exo_sha256_end(&mac->inner, digest);
        key = digest;
        length = EXO_SHA256_BYTES;
    }
    for (unsigned i = 0; i < EXO_SHA256_BLOCK; i++) block[i] = (uint8_t)((i < length ? key[i] : 0) ^ 0x36);
    exo_sha256_begin(&mac->inner);
    exo_sha256_add(&mac->inner, block, EXO_SHA256_BLOCK);
    for (unsigned i = 0; i < EXO_SHA256_BLOCK; i++) block[i] ^= 0x36 ^ 0x5c;
    exo_sha256_begin(&mac->outer);
    exo_sha256_add(&mac->outer, block, EXO_SHA256_BLOCK);
    /* The key was here, in two forms. */
    for (unsigned i = 0; i < EXO_SHA256_BLOCK; i++) ((volatile uint8_t *)block)[i] = 0;
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) ((volatile uint8_t *)digest)[i] = 0;
}

/* A hash as another was, a word and a byte at a time. */
static inline void exo_sha256_same(struct exo_sha256 *to, const struct exo_sha256 *from) {
    for (unsigned i = 0; i < 8; i++) to->state[i] = from->state[i];
    for (unsigned i = 0; i < EXO_SHA256_BLOCK; i++) to->block[i] = from->block[i];
    to->length = from->length;
}

/* The key's HMAC of two pieces of message, one after the other (the second may be empty). */
static inline void exo_hmac_sha256(const struct exo_hmac_sha256 *mac, const uint8_t *first, size_t first_length,
                                   const uint8_t *second, size_t second_length, uint8_t out[EXO_SHA256_BYTES]) {
    struct exo_sha256 hash;
    exo_sha256_same(&hash, &mac->inner);
    exo_sha256_add(&hash, first, first_length);
    exo_sha256_add(&hash, second, second_length);
    exo_sha256_end(&hash, out);
    exo_sha256_same(&hash, &mac->outer);
    exo_sha256_add(&hash, out, EXO_SHA256_BYTES);
    exo_sha256_end(&hash, out);
}

/* The first block of PBKDF2 with HMAC-SHA-256: 32 bytes from a password, a salt and a
 * number of iterations, which is not 0 (RFC 8018, 5.2, with i = 1). */
static inline void exo_pbkdf2_sha256(const uint8_t *password, size_t password_length,
                                     const uint8_t *salt, size_t salt_length, uint32_t iterations,
                                     uint8_t out[EXO_SHA256_BYTES]) {
    static const uint8_t first_block[4] = {0, 0, 0, 1};
    struct exo_hmac_sha256 mac;
    uint8_t u[EXO_SHA256_BYTES];
    exo_hmac_sha256_key(&mac, password, password_length);
    exo_hmac_sha256(&mac, salt, salt_length, first_block, sizeof(first_block), u);
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) out[i] = u[i];
    for (uint32_t round = 1; round < iterations; round++) {
        exo_hmac_sha256(&mac, u, EXO_SHA256_BYTES, u, 0, u);
        for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) out[i] ^= u[i];
    }
    /* What was made from the password is not left on the stack. */
    for (size_t i = 0; i < sizeof(mac); i++) ((volatile uint8_t *)&mac)[i] = 0;
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) ((volatile uint8_t *)u)[i] = 0;
}

/* Are two verifiers the same? Every byte is looked at whatever the answer, so that how
 * long the answer takes says nothing of where they first differ. */
static inline bool exo_verifier_equal(const uint8_t a[EXO_SHA256_BYTES], const uint8_t b[EXO_SHA256_BYTES]) {
    uint8_t different = 0;
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) different |= (uint8_t)(a[i] ^ b[i]);
    return different == 0;
}

#endif /* !_ADAPTERS_USER_SDK_EXO_PBKDF2_H_ */
