#include <stdbool.h>
#include "elf_loader.h"
#include "cap.h"
#include "sched/sched.h"
#include "mm/pmm.h"
#include "mmu.h"
#include "exo_config.h"
#include "user_abi.h"

#define ELF_MAGIC   0x464C457Fu
#define ELFCLASS64  2
#define ELFDATA2LSB 1
#define EV_CURRENT  1
#define ET_EXEC     2
#define PT_LOAD     1

#define PF_X 0x1
#define PF_W 0x2
#define PF_R 0x4

#define USER_STACK_START USER_STACK_VADDR
#define USER_STACK_END   (USER_STACK_VADDR + PAGE_SIZE)

struct __attribute__((packed)) elf64_ehdr {
    uint32_t e_magic;
    uint8_t  e_class;
    uint8_t  e_data;
    uint8_t  e_version;
    uint8_t  e_osabi;
    uint8_t  e_pad[8];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version2;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct __attribute__((packed)) elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

/* The most PT_LOAD segments a program may have. The linker script gives programs two. */
#define ELF_MAX_SEGMENTS 8

/* A PT_LOAD segment as it was checked. The image is read once: its headers into copies
 * that are checked, and each segment's bytes when it is loaded. Nothing checked is read
 * from the image again, so an image that changes underneath cannot undo a check. */
struct elf_segment {
    uint64_t vaddr;
    uint64_t offset;
    uint64_t filesz;
    uint64_t memsz;
    uint16_t rights;
};

struct elf_program {
    uint64_t           entry;
    uint16_t           count;
    struct elf_segment segments[ELF_MAX_SEGMENTS];
};

static inline bool is_power_of_two(uint64_t x) {
    return x != 0 && (x & (x - 1)) == 0;
}

static inline uint64_t page_floor(uint64_t addr) {
    return addr & ~(PAGE_SIZE - 1);
}

/* The first page boundary at or after the segment's last byte. */
static inline uint64_t segment_end(const struct elf_segment *segment) {
    return page_floor(segment->vaddr + segment->memsz + PAGE_SIZE - 1);
}

static bool pages_overlap(const struct elf_segment *a, const struct elf_segment *b) {
    return page_floor(a->vaddr) < segment_end(b) && page_floor(b->vaddr) < segment_end(a);
}

/* Check one PT_LOAD header against the image's size and the user address map. */
static bool check_segment(const struct elf64_phdr *ph, size_t elf_size, struct elf_segment *out) {
    if (ph->p_filesz > ph->p_memsz) return false;
    if (ph->p_offset > elf_size || ph->p_filesz > elf_size - ph->p_offset) return false;

    /* ELF64: p_align is 0, 1 or a power of two; above 1, p_vaddr == p_offset (mod p_align) */
    if (ph->p_align > 1 &&
        (!is_power_of_two(ph->p_align) ||
         (ph->p_vaddr & (ph->p_align - 1)) != (ph->p_offset & (ph->p_align - 1)))) return false;

    if (ph->p_vaddr < USER_CODE_BASE || ph->p_vaddr >= ARCH_USER_VADDR_MAX ||
        ph->p_memsz > ARCH_USER_VADDR_MAX - ph->p_vaddr) return false;

    *out = (struct elf_segment){
        .vaddr = ph->p_vaddr, .offset = ph->p_offset, .filesz = ph->p_filesz,
        .memsz = ph->p_memsz,
        .rights = (uint16_t)(CAP_RIGHT_READ | ((ph->p_flags & PF_W) ? CAP_RIGHT_WRITE : 0) |
                             ((ph->p_flags & PF_X) ? CAP_RIGHT_EXEC : 0)),
    };
    return true;
}

/* Read and check the image's headers. On success `program` holds everything the load
 * needs: no segment shares a page with another or with the stack, and the entry point
 * lies in a segment that may execute. */
static bool parse_image(const uint8_t *elf_data, size_t elf_size, struct elf_program *program) {
    if (!elf_data || elf_size < sizeof(struct elf64_ehdr)) return false;
    const struct elf64_ehdr eh = *(const struct elf64_ehdr *)elf_data;

    if (eh.e_magic != ELF_MAGIC || eh.e_class != ELFCLASS64 || eh.e_data != ELFDATA2LSB ||
        eh.e_version != EV_CURRENT || eh.e_type != ET_EXEC ||
        eh.e_machine != ARCH_ELF_MACHINE) return false;
    if (eh.e_ehsize < sizeof(struct elf64_ehdr) ||
        eh.e_phentsize != sizeof(struct elf64_phdr) || eh.e_phnum == 0 ||
        eh.e_phoff > elf_size ||
        (uint64_t)eh.e_phnum * sizeof(struct elf64_phdr) > elf_size - eh.e_phoff) return false;
    if (eh.e_entry < USER_CODE_BASE || eh.e_entry >= ARCH_USER_VADDR_MAX) return false;

    const struct elf_segment stack = {.vaddr = USER_STACK_START, .memsz = PAGE_SIZE};
    bool entry_valid = false;
    program->entry = eh.e_entry;
    program->count = 0;
    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        const struct elf64_phdr ph = *(const struct elf64_phdr *)
            (elf_data + eh.e_phoff + (uint64_t)i * sizeof(struct elf64_phdr));
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;

        if (program->count == ELF_MAX_SEGMENTS) return false;
        struct elf_segment *segment = &program->segments[program->count];
        if (!check_segment(&ph, elf_size, segment) || pages_overlap(segment, &stack)) return false;
        for (uint16_t j = 0; j < program->count; j++) {
            if (pages_overlap(segment, &program->segments[j])) return false;
        }
        if ((segment->rights & CAP_RIGHT_EXEC) && eh.e_entry >= segment->vaddr &&
            eh.e_entry < segment->vaddr + segment->memsz) entry_valid = true;
        program->count++;
    }
    return entry_valid;
}

/* Give the task one fresh frame per page of the segment, filled from the image where the
 * file has bytes for it and with zeroes elsewhere. */
static bool load_segment(exo_task_t tid, uint64_t space, const uint8_t *elf_data,
                         const struct elf_segment *segment) {
    uint64_t file_end = segment->vaddr + segment->filesz;

    for (uint64_t page = page_floor(segment->vaddr); page < segment_end(segment); page += PAGE_SIZE) {
        uint64_t phys = pmm_alloc_frame();
        if (!phys) return false;

        volatile uint8_t *dst = arch_phys_ptr(phys);
        for (size_t b = 0; b < PAGE_SIZE; b++) dst[b] = 0;

        uint64_t copy_start = page > segment->vaddr ? page : segment->vaddr;
        uint64_t copy_end   = page + PAGE_SIZE < file_end ? page + PAGE_SIZE : file_end;
        if (copy_end > copy_start) {
            const uint8_t *src = elf_data + segment->offset + (copy_start - segment->vaddr);
            for (uint64_t n = 0; n < copy_end - copy_start; n++) dst[copy_start - page + n] = src[n];
        }

        cap_id_t frame_cap = exo_cap_mint(tid, CAP_FRAME, phys, segment->rights);
        if (frame_cap == EXO_INVALID_CAP) {
            pmm_free_frame(phys);
            return false;
        }
        if (!exo_cap_bind_page(tid, frame_cap, space, page, segment->rights)) return false;
    }
    return true;
}

exo_task_t exo_spawn_elf(const uint8_t *elf_data, size_t elf_size, const char *name,
                         uint64_t uid, uint64_t gid, exo_task_t spawner) {
    struct elf_program program;
    if (!parse_image(elf_data, elf_size, &program)) return 0;

    /* What is made for the task comes out of its spawner's room: a capability for each
     * page of its image, and one for its stack. */
    uint64_t pages = 0;
    for (uint16_t i = 0; i < program.count; i++)
        pages += (segment_end(&program.segments[i]) - page_floor(program.segments[i].vaddr)) / PAGE_SIZE;
    if (pages >= EXO_MAX_CAPS) return 0;

    exo_task_t tid = sched_create_elf_task(name, program.entry, uid, gid, spawner, (uint32_t)pages + 1);
    if (tid == 0) return 0;

    uint64_t space = sched_get_task_space(tid);
    bool loaded = space != 0;
    for (uint16_t i = 0; loaded && i < program.count; i++) {
        loaded = load_segment(tid, space, elf_data, &program.segments[i]);
    }
    if (!loaded || !sched_activate_task(tid)) {
        sched_abort_task(tid);
        return 0;
    }
    return tid;
}
