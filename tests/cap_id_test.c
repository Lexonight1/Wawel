#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
/* Included, not linked, so the tests can set a slot's generation. */
#include "../core/cap/cap.c"

/* These tests mint only resource-less capabilities; no frame or mapping call is expected. */
uint64_t pmm_alloc_frame(void) { abort(); }
void pmm_free_frame(uint64_t phys) { (void)phys; abort(); }
bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    (void)space; (void)vaddr; (void)phys; (void)flags; abort();
}
void mmu_unmap_page(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; abort(); }
uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; abort(); }
bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    (void)space; (void)vaddr; (void)write; abort();
}

#define OWNER 7
#define SLOT_MASK CAP_SLOT_MASK

/* These tests are about the table and its IDs, not about who may fill it
 * (tests/cap_account_test.c is): the owner is given room for more than the table holds.
 * The file is included, so the count is in reach. */
static void fresh_table(void) {
    exo_cap_init();
    unassigned_room = 2 * EXO_MAX_CAPS;
    assert(exo_cap_account_open(OWNER) && exo_cap_account_open(OWNER + 1));
    assert(exo_cap_room_give(0, OWNER, EXO_MAX_CAPS + 8) && exo_cap_room_give(0, OWNER + 1, 8));
}

static cap_id_t mint(void) {
    return exo_cap_mint(OWNER, CAP_IRQ, 1, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
}

static int compare_ids(const void *a, const void *b) {
    cap_id_t x = *(const cap_id_t *)a, y = *(const cap_id_t *)b;
    return (x > y) - (x < y);
}

/* Reuse rotates through the table, so a revoked ID is not handed out again soon. */
static void test_rotation(void) {
    enum { CYCLES = 5 * EXO_MAX_CAPS };
    static cap_id_t seen[CYCLES];
    fresh_table();
    cap_id_t previous = EXO_INVALID_CAP;
    for (int i = 0; i < CYCLES; i++) {
        cap_id_t id = mint();
        assert(id != EXO_INVALID_CAP && exo_cap_lookup(OWNER, id, CAP_RIGHT_READ));
        assert((id & SLOT_MASK) != (previous & SLOT_MASK) || i == 0);
        assert(exo_cap_revoke(OWNER, id) && !exo_cap_lookup(OWNER, id, 0));
        seen[i] = previous = id;
    }
    qsort(seen, CYCLES, sizeof(seen[0]), compare_ids);
    for (int i = 1; i < CYCLES; i++) assert(seen[i] != seen[i - 1]);
}

static void test_full_table(void) {
    static cap_id_t held[EXO_MAX_CAPS];
    fresh_table();
    for (int i = 0; i < EXO_MAX_CAPS; i++) assert((held[i] = mint()) != EXO_INVALID_CAP);
    assert(mint() == EXO_INVALID_CAP);
    assert(exo_cap_revoke(OWNER, held[500]));
    cap_id_t again = mint();
    assert(again != EXO_INVALID_CAP && again != held[500] &&
           (again & SLOT_MASK) == (held[500] & SLOT_MASK));
    assert(!exo_cap_lookup(OWNER, held[500], 0) && exo_cap_lookup(OWNER, again, 0));
}

/* Leave exactly one free slot, so every mint reuses it, and return its index. */
static uint32_t one_free_slot(void) {
    fresh_table();
    for (int i = 0; i < EXO_MAX_CAPS - 1; i++) assert(mint() != EXO_INVALID_CAP);
    cap_id_t probe = mint();
    assert(probe != EXO_INVALID_CAP && exo_cap_revoke(OWNER, probe));
    return (uint32_t)(probe & SLOT_MASK);
}

/* The generation counts up through its last value, wraps to 1 and never yields ID 0;
 * each revoked ID stays rejected. */
static void test_generation_wrap(void) {
    uint32_t slot = one_free_slot();
    slot_gen[slot] = CAP_GEN_MAX - 2;
    cap_id_t previous = EXO_INVALID_CAP;
    const uint64_t expected[] = {CAP_GEN_MAX - 2, CAP_GEN_MAX - 1, CAP_GEN_MAX, 1, 2};
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        cap_id_t id = mint();
        assert(id != EXO_INVALID_CAP && (id & SLOT_MASK) == slot);
        assert(id >> CAP_SLOT_BITS == expected[i]);
        assert((int64_t)id > 0); /* the sign bit stays clear, even at the last generation */
        assert(exo_cap_lookup(OWNER, id, CAP_RIGHT_READ));
        assert(previous == EXO_INVALID_CAP || !exo_cap_lookup(OWNER, previous, 0));
        assert(exo_cap_revoke(OWNER, id));
        previous = id;
    }
}

/* An ID is compared in all 64 bits: two that share their low 32 bits are different
 * capabilities, and every operation works on one that needs more than 32. */
static void test_ids_above_32_bits(void) {
    uint32_t slot = one_free_slot();
    const uint64_t generation = (UINT64_C(1) << 40) + 5;
    slot_gen[slot] = generation;
    cap_id_t old = mint();
    assert(old > UINT32_MAX && old >> CAP_SLOT_BITS == generation);
    assert(exo_cap_revoke(OWNER, old));

    /* 2^16 generations on, the low 32 bits of the ID are the same again. */
    slot_gen[slot] = generation + (UINT64_C(1) << (32 - CAP_SLOT_BITS));
    cap_id_t id = mint();
    assert(id != old && (uint32_t)id == (uint32_t)old);
    assert(exo_cap_lookup(OWNER, id, CAP_RIGHT_READ) && !exo_cap_lookup(OWNER, old, 0));
    assert(!exo_cap_lookup(OWNER, (uint32_t)id, 0)); /* a truncated ID names nothing */
    assert(!exo_cap_revoke(OWNER, old) && !exo_cap_grant(OWNER, old, OWNER + 1, CAP_RIGHT_READ));

    assert(exo_cap_grant(OWNER, id, OWNER + 1, CAP_RIGHT_READ));
    assert(exo_cap_lookup(OWNER + 1, id, CAP_RIGHT_READ) && !exo_cap_lookup(OWNER, id, 0));
    assert(exo_cap_revoke(OWNER + 1, id) && !exo_cap_lookup(OWNER + 1, id, 0));
}

/* SYS_CAPS walks the table one capability at a time. */
static void test_listing(void) {
    fresh_table();
    cap_id_t mine[3] = {mint(), mint(), mint()};
    cap_id_t other = exo_cap_mint(OWNER + 1, CAP_IRQ, 2, CAP_RIGHT_READ);
    assert(exo_cap_revoke(OWNER, mine[1]));

    struct exo_cap_info info;
    size_t slot = 0;
    assert(exo_cap_next_info(OWNER, false, &slot, &info) && info.id == mine[0] &&
           info.owner == OWNER && info.type == CAP_IRQ && info.resource == 1 &&
           info.rights == (CAP_RIGHT_READ | CAP_RIGHT_GRANT));
    assert(exo_cap_next_info(OWNER, false, &slot, &info) && info.id == mine[2]);
    assert(!exo_cap_next_info(OWNER, false, &slot, &info) && slot == EXO_MAX_CAPS);
    assert(!exo_cap_next_info(OWNER, false, &slot, &info)); /* stays at the end */

    /* A privileged caller sees every owner's. */
    unsigned seen = 0;
    bool saw_other = false;
    for (slot = 0; exo_cap_next_info(OWNER, true, &slot, &info); seen++)
        saw_other |= info.id == other && info.owner == OWNER + 1;
    assert(seen == 3 && saw_other);
}

int main(void) {
    test_listing();
    test_rotation();
    test_full_table();
    test_generation_wrap();
    test_ids_above_32_bits();
    puts("capability ID tests passed");
    return 0;
}
