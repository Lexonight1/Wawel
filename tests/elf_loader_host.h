/* Host harness for the ELF loader (core/elf/elf_loader.c): fakes for the scheduler, the
 * frame allocator and the capability calls it makes, which record what it asked for.
 * Include it once in a test; it includes the loader itself. */
#ifndef ELF_LOADER_HOST_H
#define ELF_LOADER_HOST_H

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/elf/elf_loader.c"

enum { TID = 9, SPAWNER = 4, SPACE = 0x5000, MAX_PAGES = 16 };
#define TASK_NAME "prog.elf"
enum { TASK_UID = 1000, TASK_GID = 2000 };

/* What the loader asked the rest of the kernel to do. */
static struct { uint64_t vaddr; const uint8_t *frame; uint16_t rights; } bound[MAX_PAGES];
static unsigned bound_count, created, activated, aborted, frames_left;
static uint32_t created_caps;   /* the room the loader asked of the spawner for the task */
static uint64_t created_entry;
static void (*tamper)(void);   /* run once the image has been checked, before it is loaded */

exo_task_t sched_create_elf_task(const char *name, uint64_t entry, uint64_t uid, uint64_t gid,
                                 exo_task_t spawner, uint32_t caps) {
    assert(name && strcmp(name, TASK_NAME) == 0 && uid == TASK_UID && gid == TASK_GID);
    assert(spawner == SPAWNER);
    created++;
    created_caps = caps;
    created_entry = entry;
    if (tamper) tamper();
    return TID;
}
uint64_t sched_get_task_space(exo_task_t id) { assert(id == TID); return SPACE; }
bool sched_activate_task(exo_task_t id) { assert(id == TID); activated++; return true; }
void sched_abort_task(exo_task_t id) { assert(id == TID); aborted++; }
uint64_t pmm_alloc_frame(void) {
    if (!frames_left) return 0;
    frames_left--;
    void *frame = aligned_alloc(4096, 4096);
    assert(frame);
    memset(frame, 0xEE, 4096); /* the loader must clear what the file does not fill */
    return (uint64_t)(uintptr_t)frame;
}
void pmm_free_frame(uint64_t phys) { free((void *)(uintptr_t)phys); }
cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    assert(owner == TID && type == CAP_FRAME && rights);
    return (cap_id_t)resource; /* the frame's address stands in for its capability */
}
bool exo_cap_bind_page(exo_task_t caller, cap_id_t id, uint64_t space, uint64_t vaddr, uint16_t rights) {
    assert(caller == TID && space == SPACE && bound_count < MAX_PAGES);
    bound[bound_count].vaddr = vaddr;
    bound[bound_count].frame = (const uint8_t *)(uintptr_t)id;
    bound[bound_count++].rights = rights;
    return true;
}

/* Load `image` with `frames` frames of memory left to allocate, forgetting the last load. */
static exo_task_t spawn_image(const uint8_t *image, size_t size, unsigned frames) {
    for (unsigned i = 0; i < bound_count; i++) free((void *)(uintptr_t)bound[i].frame);
    bound_count = created = activated = aborted = 0;
    frames_left = frames;
    return exo_spawn_elf(image, size, TASK_NAME, TASK_UID, TASK_GID, SPAWNER);
}

#endif
