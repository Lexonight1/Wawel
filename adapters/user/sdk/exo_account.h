#ifndef _ADAPTERS_USER_SDK_EXO_ACCOUNT_H_
#define _ADAPTERS_USER_SDK_EXO_ACCOUNT_H_

#include "exo_pbkdf2.h"
#include "exofs/exofs.h"

/* The account of the machine's operator: what a password typed at the sign-in console is
 * checked against. It is made with the image (tools/mkfs_exo.py --root-password), lies in
 * the filesystem's superblock, and is read from the disk by the first task, which hands
 * it to the task that signs in. A password is never kept, on the disk or in memory: only
 * what PBKDF2 makes of it, which is slow to make on purpose. */
#define EXO_ACCOUNT_SALT_BYTES 16
/* The fewest iterations a verifier is taken with (NIST SP 800-63B, 5.1.1.2), and the
 * most: a disk is not to keep the console busy for as long as it likes. */
#define EXO_ACCOUNT_MIN_ITERATIONS 10000U
#define EXO_ACCOUNT_MAX_ITERATIONS 1000000U

struct exo_account {
    uint8_t  salt[EXO_ACCOUNT_SALT_BYTES];
    uint32_t iterations;   /* 0: there is no account */
    uint8_t  verifier[EXO_SHA256_BYTES];
};

static inline bool exo_account_present(const struct exo_account *account) {
    return account->iterations >= EXO_ACCOUNT_MIN_ITERATIONS &&
           account->iterations <= EXO_ACCOUNT_MAX_ITERATIONS;
}

/* The account in a superblock as it was read from the disk: none (and `account` all
 * zero) unless the sector is a whole EXOFS003 superblock, which is the one format that
 * has the fields and checksums them. A byte at a time: the first task is a built-in one. */
static inline void exo_account_from_superblock(const struct exofs_superblock *superblock,
                                               struct exo_account *account) {
    bool valid = superblock->version == EXOFS_V3_VERSION && exofs_validate_superblock(superblock);
    for (unsigned i = 0; i < EXO_ACCOUNT_SALT_BYTES; i++) account->salt[i] = valid ? superblock->account_salt[i] : 0;
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) account->verifier[i] = valid ? superblock->account_verifier[i] : 0;
    account->iterations = valid ? superblock->account_iterations : 0;
}

/* Is `password` the account's? False for no account. */
static inline bool exo_account_check(const struct exo_account *account, const uint8_t *password, size_t length) {
    uint8_t made[EXO_SHA256_BYTES];
    if (!exo_account_present(account)) return false;
    exo_pbkdf2_sha256(password, length, account->salt, EXO_ACCOUNT_SALT_BYTES, account->iterations, made);
    bool same = exo_verifier_equal(made, account->verifier);
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) ((volatile uint8_t *)made)[i] = 0;
    return same;
}

#endif /* !_ADAPTERS_USER_SDK_EXO_ACCOUNT_H_ */
