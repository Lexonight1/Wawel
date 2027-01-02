/* Host harness for starting a program (adapters/user/sdk/exo_spawn.h): stands in for the
 * kernel's calls it makes, holds each to the kernel's rules, and records what the new
 * task was given. Include it once in a test; it includes the loader itself. */
#ifndef SPAWN_HOST_H
#define SPAWN_HOST_H

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../adapters/user/sdk/exo_user.h"
#include "user_abi.h"

enum { TID = 9, MAX_PAGES = 16 };
#define PAGE ((uint64_t)ARCH_PAGE_SIZE)
#define TASK_NAME "prog.elf"
enum { TASK_UID = 1000, TASK_GID = 2000 };

/* The spawner's frames: capability i + 1 is frames[i]. The window is a page of this
 * program's own memory, which a bound frame's bytes are copied into and out of. */
enum frame_state { NO_FRAME, OWN, BOUND, GIVEN };
static struct { enum frame_state state; uint64_t vaddr; uint16_t rights; uint8_t bytes[4096]; } frames[MAX_PAGES];
static uint8_t window_page[4096] __attribute__((aligned(4096)));
#define WINDOW ((uint64_t)(uintptr_t)window_page)

static unsigned bound_count, created, started, dropped, frames_left, disk_reads, peak_own;
static uint32_t room_given;
static uint64_t started_at;
static bool refuse_room, refuse_start;
static void (*tamper)(void);   /* run once the image has been checked, before it is loaded */

static exo_task_t fake_task_create(const char *name, uint64_t uid, uint64_t gid) {
    assert(!strcmp(name, TASK_NAME) && uid == TASK_UID && gid == TASK_GID);
    created++;
    if (tamper) tamper();
    return TID;
}
static int64_t fake_allowance(exo_task_t task, uint32_t caps, uint32_t tasks) {
    assert(task == TID && tasks == 0);
    if (refuse_room) return -1;
    room_given += caps;
    return 0;
}
static cap_id_t fake_mint_frame(uint16_t rights) {
    assert((rights & CAP_RIGHT_GRANT) && created == 1);
    unsigned own = 1;
    for (unsigned i = 0; i < MAX_PAGES; i++) own += frames[i].state == OWN || frames[i].state == BOUND;
    if (own > peak_own) peak_own = own;
    for (unsigned i = 0; i < MAX_PAGES && frames_left; i++) {
        if (frames[i].state != NO_FRAME) continue;
        frames_left--;
        frames[i].state = OWN;
        memset(frames[i].bytes, 0, 4096); /* as the kernel makes a frame */
        return i + 1;
    }
    return EXO_INVALID_CAP;
}
static int64_t fake_bind(cap_id_t cap, uint64_t vaddr, uint16_t rights) {
    assert(vaddr == WINDOW && rights == (CAP_RIGHT_READ | CAP_RIGHT_WRITE) && frames[cap - 1].state == OWN);
    for (unsigned i = 0; i < MAX_PAGES; i++) assert(frames[i].state != BOUND); /* the window is free */
    frames[cap - 1].state = BOUND;
    memcpy(window_page, frames[cap - 1].bytes, 4096);
    return 0;
}
static int64_t fake_unbind(cap_id_t cap) {
    assert(frames[cap - 1].state == BOUND);
    frames[cap - 1].state = OWN;
    memcpy(frames[cap - 1].bytes, window_page, 4096);
    memset(window_page, 0xEE, 4096); /* nothing is mapped there now */
    return 0;
}
static int64_t fake_revoke(cap_id_t cap) {
    assert(frames[cap - 1].state == OWN || frames[cap - 1].state == BOUND);
    frames[cap - 1].state = NO_FRAME;
    return 0;
}
static int64_t fake_task_map(exo_task_t task, cap_id_t cap, uint64_t vaddr, uint16_t rights) {
    assert(task == TID && !started && !dropped && frames[cap - 1].state == OWN);
    assert(vaddr % PAGE == 0 && vaddr >= USER_CODE_BASE && vaddr < ARCH_USER_VADDR_MAX);
    for (unsigned i = 0; i < MAX_PAGES; i++) assert(frames[i].state != GIVEN || frames[i].vaddr != vaddr);
    frames[cap - 1].state = GIVEN;
    frames[cap - 1].vaddr = vaddr;
    frames[cap - 1].rights = rights;
    bound_count++;
    return 0;
}
static int64_t fake_task_start(exo_task_t task, uint64_t entry) {
    assert(task == TID && !started && !dropped);
    if (refuse_start) return -1;
    started++;
    started_at = entry;
    return 0;
}
static int64_t fake_task_drop(exo_task_t task) {
    assert(task == TID && !started);
    dropped++;
    return 0;
}

/* A disk whose sectors are this program's bytes, one disk. */
static const uint8_t *disk_bytes;
static uint32_t disk_first, disk_count, disk_bad = UINT32_MAX;
static int64_t fake_disk_read(cap_id_t disk, uint32_t lba, uint8_t count, void *to) {
    assert(disk == 77 && count && lba >= disk_first && lba + count <= disk_first + disk_count);
    disk_reads++;
    if (disk_bad >= lba && disk_bad < lba + count) return -1;
    memcpy(to, disk_bytes + (size_t)(lba - disk_first) * SECTOR_SIZE, (size_t)count * SECTOR_SIZE);
    return 0;
}

#define sys_task_create    fake_task_create
#define sys_task_map       fake_task_map
#define sys_task_start     fake_task_start
#define sys_task_drop      fake_task_drop
#define sys_allowance_give fake_allowance
#define sys_cap_mint_frame fake_mint_frame
#define sys_cap_bind       fake_bind
#define sys_cap_unbind     fake_unbind
#define sys_cap_revoke     fake_revoke
#define sys_disk_read      fake_disk_read
#include "../adapters/user/sdk/exo_spawn.h"

/* The page the new task was given at `vaddr`, or -1. */
static int given(uint64_t vaddr) {
    for (int i = 0; i < MAX_PAGES; i++)
        if (frames[i].state == GIVEN && frames[i].vaddr == vaddr) return i;
    return -1;
}

/* Start `image` with `count` frames of memory left to take, forgetting the last. */
static exo_task_t spawn_from(const struct exo_image *image, unsigned count) {
    for (unsigned i = 0; i < MAX_PAGES; i++) frames[i].state = NO_FRAME;
    bound_count = created = started = dropped = room_given = disk_reads = peak_own = 0;
    started_at = 0;
    frames_left = count;
    exo_task_t task = exo_spawn(image, WINDOW, TASK_NAME, TASK_UID, TASK_GID);
    /* Started or ended, never left half made; and no frame is left with the spawner. */
    assert(task ? task == TID && created == 1 && started == 1 && !dropped
                : !started && dropped == created);
    for (unsigned i = 0; i < MAX_PAGES; i++) assert(frames[i].state == NO_FRAME || frames[i].state == GIVEN);
    return task;
}

/* From memory of exactly this size, so that a read past its end is one the sanitizer sees. */
static exo_task_t spawn_image(const uint8_t *bytes, size_t size, unsigned count) {
    struct exo_image image = exo_memory_image(bytes, (uint32_t)size);
    return spawn_from(&image, count);
}

#endif
