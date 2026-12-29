#ifndef _EXO_ELF_LOADER_H_
#define _EXO_ELF_LOADER_H_

#include <stdint.h>
#include <stddef.h>
#include "cap.h"

/* Check a 64-bit ELF image in memory, map its PT_LOAD segments (at most 8) into a fresh
 * address space and start a task there under `name` (a kernel string; the task keeps its
 * first 15 characters). Returns the new task, or 0 on failure. Each
 * header is read once and loaded from the checked copy. The image is still to be kernel
 * memory, as SYS_SPAWN_ELF supplies it: the loader does not open the user-access window.
 * The task is `spawner`'s: the capabilities made for it, one for each page of its image
 * and one for its stack, come out of the spawner's room (sched.h). */
exo_task_t exo_spawn_elf(const uint8_t *elf_data, size_t elf_size, const char *name,
                         uint64_t uid, uint64_t gid, exo_task_t spawner);

#endif /* !_EXO_ELF_LOADER_H_ */
