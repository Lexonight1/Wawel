/* SHA-256, HMAC-SHA-256 and PBKDF2 as a password is checked with them
 * (adapters/user/sdk/exo_pbkdf2.h), against the standards' own values: FIPS 180-4's
 * examples, RFC 4231's test cases 1, 2 and 6, and RFC 7914's two vectors for PBKDF2 with
 * HMAC-SHA-256 (section 11). The values the standards do not print are OpenSSL's, through
 * Python: hashlib.sha256(...), hmac.new(key, message, "sha256"),
 * hashlib.pbkdf2_hmac("sha256", password, salt, iterations, 32). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "exo_pbkdf2.h"

static void expect(const uint8_t got[EXO_SHA256_BYTES], const char *hex) {
    char text[2 * EXO_SHA256_BYTES + 1];
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) sprintf(text + 2 * i, "%02x", got[i]);
    if (strcmp(text, hex) != 0) {
        fprintf(stderr, "got      %s\nexpected %s\n", text, hex);
        assert(0);
    }
}

static void sha256(const char *message, size_t length, const char *hex) {
    struct exo_sha256 hash;
    uint8_t out[EXO_SHA256_BYTES];
    exo_sha256_begin(&hash);
    exo_sha256_add(&hash, (const uint8_t *)message, length);
    exo_sha256_end(&hash, out);
    expect(out, hex);
    /* The same in pieces of every size up to a block and a bit: where a piece ends is
     * nothing to the hash. */
    for (size_t piece = 1; piece <= EXO_SHA256_BLOCK + 3 && piece < length; piece++) {
        exo_sha256_begin(&hash);
        for (size_t at = 0; at < length; at += piece)
            exo_sha256_add(&hash, (const uint8_t *)message + at, length - at < piece ? length - at : piece);
        exo_sha256_end(&hash, out);
        expect(out, hex);
    }
}

static void hmac(const uint8_t *key, size_t key_length, const char *message, const char *hex) {
    struct exo_hmac_sha256 mac;
    uint8_t out[EXO_SHA256_BYTES];
    size_t length = strlen(message);
    exo_hmac_sha256_key(&mac, key, key_length);
    exo_hmac_sha256(&mac, (const uint8_t *)message, length, 0, 0, out);
    expect(out, hex);
    /* In two pieces, and a second time with the same key. */
    exo_hmac_sha256(&mac, (const uint8_t *)message, length / 2, (const uint8_t *)message + length / 2,
                    length - length / 2, out);
    expect(out, hex);
}

static void pbkdf2(const char *password, const uint8_t *salt, size_t salt_length, uint32_t iterations,
                   const char *hex) {
    uint8_t out[EXO_SHA256_BYTES];
    exo_pbkdf2_sha256((const uint8_t *)password, strlen(password), salt, salt_length, iterations, out);
    expect(out, hex);
}

int main(void) {
    static char block[1000000];
    sha256("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56,
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    /* On each side of where the length no longer fits the last block, and a whole block. */
    memset(block, 'x', 64);
    sha256(block, 55, "d5e285683cd4efc02d021a5c62014694958901005d6f71e89e0989fac77e4072");
    sha256(block, 56, "04c26261370ee7541549d16dee320c723e3fd14671e66a099afe0a377c16888e");
    sha256(block, 64, "7ce100971f64e7001e8fe5a51973ecdfe1ced42befe7ee8d5fd6219506b5393c");
    memset(block, 'a', sizeof(block));
    struct exo_sha256 hash;
    uint8_t out[EXO_SHA256_BYTES];
    exo_sha256_begin(&hash);
    exo_sha256_add(&hash, (const uint8_t *)block, sizeof(block));
    exo_sha256_end(&hash, out);
    expect(out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    uint8_t key[131];
    memset(key, 0x0b, 20);
    hmac(key, 20, "Hi There", "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    hmac((const uint8_t *)"Jefe", 4, "what do ya want for nothing?",
         "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    memset(key, 0xaa, 131);
    hmac(key, 131, "Test Using Larger Than Block-Size Key - Hash Key First",
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    /* A key of exactly a block is used as it is; one byte more and it is hashed first. */
    memset(key, 'k', 65);
    hmac(key, 64, "m", "3b7a8d453e76edb519238a515105a57508d0f169f480ebeee120a9e7803289fa");
    hmac(key, 65, "m", "c2d7d4c2256ddb097409ec0c67e1d58fa1a007fc6932cac0d892a525d08af7cc");

    pbkdf2("passwd", (const uint8_t *)"salt", 4, 1,
           "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    pbkdf2("passwd", (const uint8_t *)"salt", 4, 2,
           "2d412f896e76685e30df569f0a740634e31f031f749d607d9e44210bffb91a6a");
    pbkdf2("Password", (const uint8_t *)"NaCl", 4, 80000,
           "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56");
    /* An account as the image tool makes one: 16 bytes of salt, 10,000 iterations. */
    uint8_t salt[40];
    for (unsigned i = 0; i < 16; i++) salt[i] = (uint8_t)i;
    pbkdf2("wawel", salt, 16, 10000, "47c7e30cef3d203fbfac6f1d5d69f6ee42c8ad49b0f8fe2b8a4b0d85e5cc1e66");
    /* A password longer than a block, and a salt longer than a hash. */
    memset(block, 'p', 100);
    block[100] = '\0';
    memset(salt, 's', 40);
    pbkdf2(block, salt, 40, 3, "680f82699c21d6fe4e72fe739abc439358c93aeeb367b3630a689ab84d59f7ce");

    /* Two verifiers are the same only if every byte is. */
    uint8_t a[EXO_SHA256_BYTES], b[EXO_SHA256_BYTES];
    memset(a, 7, sizeof(a));
    memset(b, 7, sizeof(b));
    assert(exo_verifier_equal(a, b));
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) {
        b[i] ^= 1;
        assert(!exo_verifier_equal(a, b));
        b[i] ^= 1;
        b[i] ^= 0x80;
        assert(!exo_verifier_equal(a, b));
        b[i] ^= 0x80;
    }
    puts("SHA-256, HMAC and PBKDF2 tests passed");
    return 0;
}
