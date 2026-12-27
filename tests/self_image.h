/* For a test program that starts further copies of itself: its own ELF image, read from
 * the filesystem into memory of its own, ready for sys_spawn_elf() or sys_spawn_as(). */
#ifndef _TESTS_SELF_IMAGE_H_
#define _TESTS_SELF_IMAGE_H_

#include "exo_fs.h"
#include "exo_ns.h"

#define SELF_IMAGE_VADDR USER_FS_BUF_VADDR
#define SELF_IMAGE_PAGES 4

/* Read the file `name` to SELF_IMAGE_VADDR, in frames minted here. `ns` is the name
 * service the shell names in a program's boot frame. False if the filesystem service is
 * not there, the file does not fit in SELF_IMAGE_PAGES pages, or it cannot be read. */
static bool self_image_load(exo_task_t ns, const char *name, uint32_t *size) {
    exo_task_t fs = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "exofs");
    if (!fs) return false;
    for (int i = 0; i < SELF_IMAGE_PAGES; i++) {
        cap_id_t cap = sys_cap_mint_frame(CAP_RIGHT_ALL);
        if (cap == EXO_INVALID_CAP ||
            sys_cap_bind(cap, SELF_IMAGE_VADDR + (uint64_t)i * ARCH_PAGE_SIZE,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) return false;
    }
    uint32_t offset = 0, total = 0;
    do {
        uint32_t got = 0;
        if (exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_READ, name,
                       offset, 0, NULL, (void *)(SELF_IMAGE_VADDR + offset),
                       SELF_IMAGE_PAGES * ARCH_PAGE_SIZE - offset, &got, &total) != 0 ||
            total > SELF_IMAGE_PAGES * ARCH_PAGE_SIZE || (got == 0 && offset < total))
            return false;
        offset += got;
    } while (offset < total);
    *size = total;
    return total != 0;
}

#endif /* !_TESTS_SELF_IMAGE_H_ */
