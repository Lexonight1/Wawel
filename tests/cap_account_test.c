/* What a task may come to hold: the room each task has in the capability table
 * (core/cap/cap.h), who a capability is counted for, and that nothing is ever counted
 * twice or lost. The table's own code runs; memory is a few frames of this program. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "cap/cap.h"
#include "mm/pmm.h"
#include "mmu.h"

#define FRAMES 32
static _Alignas(4096) uint8_t memory[FRAMES][PAGE_SIZE];
static bool taken[FRAMES];
static unsigned frames_out;

uint64_t pmm_alloc_frame(void) {
    for (int i = 0; i < FRAMES; i++) {
        if (taken[i]) continue;
        taken[i] = true;
        frames_out++;
        return (uint64_t)(uintptr_t)memory[i];
    }
    return 0;
}

void pmm_free_frame(uint64_t phys) {
    size_t i = (size_t)(((uintptr_t)phys - (uintptr_t)memory) / PAGE_SIZE);
    assert(i < FRAMES && taken[i]);
    taken[i] = false;
    frames_out--;
}

/* One page mapped for each address space, which is all a pin needs here. */
static struct { uint64_t space, vaddr, phys, flags; } pages[4];

bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    for (int i = 0; i < 4; i++) {
        if (pages[i].space) continue;
        pages[i].space = space, pages[i].vaddr = vaddr, pages[i].phys = phys, pages[i].flags = flags;
        return true;
    }
    return false;
}

void mmu_unmap_page(uint64_t space, uint64_t vaddr) {
    for (int i = 0; i < 4; i++)
        if (pages[i].space == space && pages[i].vaddr == vaddr) pages[i].space = 0;
}

uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) {
    for (int i = 0; i < 4; i++)
        if (pages[i].space == space && pages[i].vaddr == (vaddr & ~(PAGE_SIZE - 1)))
            return pages[i].phys + (vaddr & (PAGE_SIZE - 1));
    return 0;
}

bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    for (int i = 0; i < 4; i++)
        if (pages[i].space == space && pages[i].vaddr == (vaddr & ~(PAGE_SIZE - 1)))
            return !write || (pages[i].flags & MMU_MAP_WRITE);
    return false;
}

#define ALL (EXO_MAX_CAPS - EXO_KERNEL_CAPS)
#define RW (CAP_RIGHT_READ | CAP_RIGHT_WRITE)

/* Who a capability is counted for, written a second time: the table's own rule is what
 * is being tested. */
static exo_task_t counted_for(const struct exo_cap_info *cap) {
    if (cap->type == CAP_REPLY) return (exo_task_t)cap->resource;
    if (cap->type == CAP_DMA_PIN) return (exo_task_t)cap->bound_vaddr;
    return cap->type == CAP_SYNC_REPLY ? 0 : cap->owner;
}

/* Every capability a task is counted for, and every bit of room, add up to what there
 * was to give: nothing is counted twice and nothing is lost. `gone` is what was let go
 * on purpose, to an heir that has no count. */
static void check_conserved(unsigned gone) {
    unsigned counted = 0;
    size_t slot = 0;
    struct exo_cap_info cap;
    while (exo_cap_next_info(0, true, &slot, &cap)) counted += counted_for(&cap) != 0;
    unsigned room = exo_cap_room(0);
    for (exo_task_t task = 1; task <= 40; task++) room += exo_cap_room(task);
    assert(counted + room + gone == ALL);
}

static void start(void) {
    exo_cap_init();
    for (int i = 0; i < 4; i++) pages[i].space = 0;
    assert(exo_cap_room(0) == ALL);
    assert(exo_cap_account_open(1) && exo_cap_room_give(0, 1, ALL));
    assert(exo_cap_room(0) == 0 && exo_cap_room(1) == ALL);
}

static void test_counts(void) {
    exo_cap_init();
    /* A task that has no count is given nothing. */
    assert(!exo_cap_mint(1, CAP_ENDPOINT, 1, RW));
    assert(!exo_cap_room_give(0, 1, 1) && exo_cap_room(1) == 0);
    assert(!exo_cap_account_open(0));
    assert(exo_cap_account_open(1) && !exo_cap_account_open(1));
    /* With a count and no room, still nothing, and no frame is taken for it. */
    assert(!exo_cap_mint(1, CAP_FRAME, 0, RW) && frames_out == 0);
    assert(!exo_cap_room_give(0, 1, ALL + 1) && exo_cap_room(0) == ALL);
    assert(exo_cap_room_give(0, 1, 2) && exo_cap_room(1) == 2 && exo_cap_room(0) == ALL - 2);

    cap_id_t frame = exo_cap_mint(1, CAP_FRAME, 0, RW | CAP_RIGHT_GRANT);
    cap_id_t endpoint = exo_cap_mint(1, CAP_ENDPOINT, 1, RW | CAP_RIGHT_GRANT);
    assert(frame && endpoint && exo_cap_room(1) == 0 && frames_out == 1);
    assert(!exo_cap_mint(1, CAP_ENDPOINT, 1, RW));
    assert(!exo_cap_dup(1, endpoint, 1, RW));
    check_conserved(0);
    assert(exo_cap_revoke(1, frame) && exo_cap_room(1) == 1 && frames_out == 0);
    cap_id_t copy = exo_cap_dup(1, endpoint, 1, RW);
    assert(copy && exo_cap_room(1) == 0);
    assert(exo_cap_revoke(1, copy) && exo_cap_revoke(1, endpoint) && exo_cap_room(1) == 2);

    /* What the kernel holds for itself, and the reply right of a synchronous call, are on
     * nobody's count. */
    cap_id_t kernels = exo_cap_mint(0, CAP_DOORBELL, 5, CAP_RIGHT_WRITE);
    cap_id_t call = exo_cap_mint(1, CAP_SYNC_REPLY, 2, CAP_RIGHT_WRITE);
    assert(kernels && call && exo_cap_room(1) == 2 && exo_cap_room(0) == ALL - 2);
    assert(exo_cap_revoke(0, kernels) && exo_cap_revoke(0, call) && exo_cap_room(1) == 2);
    check_conserved(0);

    /* Sixteen tasks have a count, and no more. */
    for (exo_task_t task = 2; task <= EXO_CAP_ACCOUNTS; task++) assert(exo_cap_account_open(task));
    assert(!exo_cap_account_open(EXO_CAP_ACCOUNTS + 1));
    exo_cap_account_close(5, 0);
    assert(exo_cap_account_open(EXO_CAP_ACCOUNTS + 1));
}

static void test_giving_room(void) {
    start();
    assert(!exo_cap_room_give(1, 2, 10));                 /* nobody to give it to */
    assert(exo_cap_account_open(2));
    assert(!exo_cap_room_give(1, 1, 10));
    assert(!exo_cap_room_give(1, 2, ALL + 1) && exo_cap_room(1) == ALL && exo_cap_room(2) == 0);
    assert(!exo_cap_room_give(3, 2, 1));                  /* nobody to take it from */
    assert(exo_cap_room_give(1, 2, 10) && exo_cap_room(1) == ALL - 10 && exo_cap_room(2) == 10);
    assert(exo_cap_room_give(2, 1, 4) && exo_cap_room(2) == 6);
    /* Room that is in use cannot be given away. */
    for (int i = 0; i < 6; i++) assert(exo_cap_mint(2, CAP_ENDPOINT, 2, RW));
    assert(!exo_cap_room_give(2, 1, 1));
    check_conserved(0);
}

static void test_change_of_owner(void) {
    start();
    assert(exo_cap_account_open(2) && exo_cap_account_open(3) && exo_cap_room_give(1, 2, 1));
    cap_id_t first = exo_cap_mint(1, CAP_ENDPOINT, 1, RW | CAP_RIGHT_GRANT);
    cap_id_t second = exo_cap_mint(1, CAP_ENDPOINT, 1, RW | CAP_RIGHT_GRANT);
    uint32_t before = exo_cap_room(1);
    /* A capability goes onto its new owner's count and off the old one's. */
    assert(exo_cap_grant(1, first, 2, RW | CAP_RIGHT_GRANT));
    assert(exo_cap_room(1) == before + 1 && exo_cap_room(2) == 0);
    /* An owner with no room is given nothing, and nothing changes. */
    assert(!exo_cap_grant(1, second, 2, RW) && exo_cap_lookup(1, second, RW));
    assert(!exo_cap_grant(1, second, 3, RW) && exo_cap_lookup(1, second, RW));
    assert(!exo_cap_grant(1, second, 9, RW) && exo_cap_lookup(1, second, RW));
    assert(exo_cap_room(1) == before + 1);
    /* To oneself it stays where it is. */
    assert(exo_cap_grant(2, first, 2, RW | CAP_RIGHT_GRANT) && exo_cap_room(2) == 0);
    assert(exo_cap_grant(2, first, 1, RW) && exo_cap_room(2) == 1 && exo_cap_room(1) == before);
    check_conserved(0);
}

static void test_reply_capability(void) {
    start();
    assert(exo_cap_account_open(2) && exo_cap_room_give(1, 2, 3));
    /* Task 2 asks: its reply capability is on its own count, and stays there when the
     * server, which has room for nothing, is given it. */
    assert(exo_cap_account_open(3));
    cap_id_t reply = exo_cap_mint(2, CAP_REPLY, 2, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    assert(reply && exo_cap_room(2) == 2);
    assert(exo_cap_grant(2, reply, 3, CAP_RIGHT_WRITE) && exo_cap_room(2) == 2 && exo_cap_room(3) == 0);
    check_conserved(0);
    /* Whoever lets go of it, the room is the asker's again. */
    assert(exo_cap_revoke(3, reply) && exo_cap_room(2) == 3 && exo_cap_room(3) == 0);
    reply = exo_cap_mint(2, CAP_REPLY, 2, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    assert(exo_cap_grant(2, reply, 3, CAP_RIGHT_WRITE));
    assert(exo_cap_revoke(2, reply) && exo_cap_room(2) == 3);

    /* A task that ends: what it held of its own goes, the reply capabilities others
     * hold for it go, and those it held for others are theirs again. */
    cap_id_t for_two = exo_cap_mint(2, CAP_REPLY, 2, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    cap_id_t for_one = exo_cap_mint(1, CAP_REPLY, 1, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    uint32_t ones = exo_cap_room(1);
    assert(exo_cap_grant(2, for_two, 1, CAP_RIGHT_WRITE) && exo_cap_grant(1, for_one, 2, CAP_RIGHT_WRITE));
    assert(exo_cap_mint(2, CAP_ENDPOINT, 2, RW) && exo_cap_room(2) == 1);
    assert(exo_cap_revoke_by_owner(2) == 3);
    assert(exo_cap_room(2) == 3 && exo_cap_room(1) == ones + 1);
    exo_cap_account_close(2, 1);
    assert(exo_cap_room(2) == 0 && exo_cap_room(1) == ones + 4);
    check_conserved(0);
}

static void test_pins(void) {
    const uint64_t space = 0x1000, address = 0x71000000;
    uint64_t phys;
    start();
    assert(exo_cap_account_open(2) && exo_cap_room_give(1, 2, 3));
    cap_id_t frame = exo_cap_mint(2, CAP_FRAME, 0, RW);
    assert(frame && exo_cap_bind_page(2, frame, space, address, RW) && exo_cap_room(2) == 2);
    /* A pin is the kernel's and on the count of the task whose request it serves. */
    cap_id_t pin = exo_cap_pin_dma_frame(2, space, address, 512, true, &phys);
    cap_id_t other = exo_cap_pin_dma_frame(2, space, address + 512, 512, false, &phys);
    assert(pin && other && exo_cap_room(2) == 0 && exo_cap_lookup(0, pin, 0));
    assert(!exo_cap_pin_dma_frame(2, space, address, 512, true, &phys));   /* no room */
    check_conserved(0);
    assert(exo_cap_unpin_dma_frame(other) && exo_cap_room(2) == 1);

    /* The task ends while the device still holds the frame: the pin is its heir's to
     * get the room back for, and the frame is kept until the pin goes. */
    assert(exo_cap_revoke_by_owner(2) == 1 && frames_out == 1);
    uint32_t ones = exo_cap_room(1);
    exo_cap_account_close(2, 1);
    assert(exo_cap_room(1) == ones + 2);
    check_conserved(0);
    assert(exo_cap_unpin_dma_frame(pin) && exo_cap_room(1) == ones + 3 && frames_out == 0);
    check_conserved(0);

    /* With no heir that has a count, what the task had is on nobody's from then on. */
    assert(exo_cap_account_open(3) && exo_cap_room_give(1, 3, 4));
    frame = exo_cap_mint(3, CAP_FRAME, 0, RW);
    assert(exo_cap_bind_page(3, frame, space, address, RW));
    pin = exo_cap_pin_dma_frame(3, space, address, 512, true, &phys);
    assert(pin && exo_cap_revoke_by_owner(3) == 1);
    exo_cap_account_close(3, 7);
    check_conserved(4);   /* its room of 3 and its pin, which is counted for nobody now */
    ones = exo_cap_room(1);
    assert(exo_cap_unpin_dma_frame(pin) && exo_cap_room(1) == ones);
    check_conserved(4);
}

static void test_full_table(void) {
    const uint64_t space = 0x1000, address = 0x71000000;
    uint64_t phys;
    start();
    /* No frame is left: the room for its capability is not spent. */
    cap_id_t frames[FRAMES];
    for (int i = 0; i < FRAMES; i++) assert((frames[i] = exo_cap_mint(1, CAP_FRAME, 0, RW)));
    assert(!exo_cap_mint(1, CAP_FRAME, 0, RW) && exo_cap_room(1) == ALL - FRAMES);
    for (int i = 1; i < FRAMES; i++) assert(exo_cap_revoke(1, frames[i]));
    assert(exo_cap_bind_page(1, frames[0], space, address, RW) && exo_cap_room(1) == ALL - 1);
    /* The kernel may fill the table beyond what it kept for itself; a task with room is
     * then refused, and its room is not spent on what it did not get. */
    unsigned made = 0;
    while (exo_cap_mint(0, CAP_DOORBELL, made, CAP_RIGHT_WRITE)) made++;
    assert(made == EXO_MAX_CAPS - 1);
    assert(!exo_cap_mint(1, CAP_ENDPOINT, 1, RW) && exo_cap_room(1) == ALL - 1);
    assert(!exo_cap_mint(1, CAP_FRAME, 0, RW) && exo_cap_room(1) == ALL - 1 && frames_out == 1);
    assert(!exo_cap_pin_dma_frame(1, space, address, 512, true, &phys) && exo_cap_room(1) == ALL - 1);
}

/* Three tasks do whatever comes, 20,000 times: after each step the books balance. */
static void test_any_order(void) {
    start();
    assert(exo_cap_account_open(2) && exo_cap_account_open(3));
    assert(exo_cap_room_give(1, 2, 40) && exo_cap_room_give(1, 3, 15));
    cap_id_t held[64] = {0};
    srand(7);
    for (int step = 0; step < 20000; step++) {
        exo_task_t task = (exo_task_t)(1 + rand() % 3), peer = (exo_task_t)(1 + rand() % 3);
        cap_id_t *place = &held[rand() % 64];
        switch (rand() % 6) {
        case 0:
            if (!*place) *place = exo_cap_mint(task, CAP_ENDPOINT, task, RW | CAP_RIGHT_GRANT);
            break;
        case 1:
            if (!*place) *place = exo_cap_mint(task, CAP_REPLY, task, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
            break;
        case 2:
            if (*place) exo_cap_grant(task, *place, peer, RW | CAP_RIGHT_GRANT);
            break;
        case 3:
            if (*place && exo_cap_revoke(task, *place)) *place = 0;
            break;
        case 4:
            exo_cap_room_give(task, peer, (uint32_t)(rand() % 5));
            break;
        default:
            if (*place && !exo_cap_lookup(1, *place, 0) && !exo_cap_lookup(2, *place, 0) &&
                !exo_cap_lookup(3, *place, 0)) *place = 0;
            break;
        }
        check_conserved(0);
    }
}

int main(void) {
    test_counts();
    test_giving_room();
    test_change_of_owner();
    test_reply_capability();
    test_pins();
    test_full_table();
    test_any_order();
    puts("Capability room tests passed");
    return 0;
}
