#ifndef _LIBOS_EXO_SPAWN_H_
#define _LIBOS_EXO_SPAWN_H_

#include "exo_user.h"
#include "user_abi.h"

/* Starting a program from its ELF image. The kernel makes an empty task, moves frames
 * into it and starts it (SYS_TASK_CREATE to SYS_TASK_START); what a program is, is known
 * here, in whoever starts one: the image is read and checked, each page of it is filled
 * in a frame of the spawner's own and the frame becomes the new task's.
 *
 * No image is too large but for the room it takes: one capability for each page, out of
 * the spawner's, and one page of the spawner's memory at a time. */

/* Where an image comes from: a function that copies `length` bytes at `offset` of it to
 * `to`, within its size. It is asked for a page at most, and for what a page of the
 * program has of the file, so the whole image need never be in memory. */
struct exo_image {
    bool     (*read)(void *from, uint32_t offset, void *to, uint32_t length);
    void      *from;
    uint32_t   size;
};

#define ELF_MAGIC   0x464C457Fu
#define ELFCLASS32  1
#define ELFCLASS64  2
#define ELFDATA2LSB 1
#define EV_CURRENT  1
#define ET_EXEC     2
#define PT_LOAD     1

#define PF_X 0x1
#define PF_W 0x2
#define PF_R 0x4

/* The headers of a file of the machine's own class. In the two classes an address and an
 * offset have the width of a register, and a program header has its flags elsewhere. */
#if ARCH_ELF_CLASS == ELFCLASS64
typedef uint64_t elf_addr_t;
#define ELF_EHDR_SIZE 64
#define ELF_PHDR_SIZE 56
#elif ARCH_ELF_CLASS == ELFCLASS32
typedef uint32_t elf_addr_t;
#define ELF_EHDR_SIZE 52
#define ELF_PHDR_SIZE 32
#else
#error "the architecture's programs are of no ELF class"
#endif

struct elf_ehdr {
    uint32_t   e_magic;
    uint8_t    e_class;
    uint8_t    e_data;
    uint8_t    e_version;
    uint8_t    e_osabi;
    uint8_t    e_pad[8];
    uint16_t   e_type;
    uint16_t   e_machine;
    uint32_t   e_version2;
    elf_addr_t e_entry;
    elf_addr_t e_phoff;
    elf_addr_t e_shoff;
    uint32_t   e_flags;
    uint16_t   e_ehsize;
    uint16_t   e_phentsize;
    uint16_t   e_phnum;
    uint16_t   e_shentsize;
    uint16_t   e_shnum;
    uint16_t   e_shstrndx;
};
_Static_assert(sizeof(struct elf_ehdr) == ELF_EHDR_SIZE, "the header as the file has it");

struct elf_phdr {
    uint32_t   p_type;
#if ARCH_ELF_CLASS == ELFCLASS64
    uint32_t   p_flags;
#endif
    elf_addr_t p_offset;
    elf_addr_t p_vaddr;
    elf_addr_t p_paddr;
    elf_addr_t p_filesz;
    elf_addr_t p_memsz;
#if ARCH_ELF_CLASS == ELFCLASS32
    uint32_t   p_flags;
#endif
    elf_addr_t p_align;
};
_Static_assert(sizeof(struct elf_phdr) == ELF_PHDR_SIZE, "a program header as the file has it");

/* The most PT_LOAD segments a program may have (the linker script gives programs two),
 * and the most program headers that are looked through for them. */
#define ELF_MAX_SEGMENTS 8
#define ELF_MAX_HEADERS  64

/* A PT_LOAD segment as it was checked. Headers are read once, into copies that are
 * checked, and nothing checked is read again: an image that changes underneath makes a
 * program that does not work, and harms nobody else. */
struct elf_segment {
    uint64_t vaddr;
    uint64_t offset;
    uint64_t filesz;
    uint64_t memsz;
    uint16_t rights;
};

struct elf_program {
    uint64_t           entry;
    uint32_t           pages;  /* of all segments together */
    uint16_t           count;
    struct elf_segment segments[ELF_MAX_SEGMENTS];
};

static inline uint64_t elf_page_floor(uint64_t addr) {
    return addr & ~(uint64_t)(ARCH_PAGE_SIZE - 1);
}

/* The first page boundary at or after the segment's last byte. */
static inline uint64_t elf_segment_end(const struct elf_segment *segment) {
    return elf_page_floor(segment->vaddr + segment->memsz + ARCH_PAGE_SIZE - 1);
}

static inline bool elf_pages_overlap(const struct elf_segment *a, const struct elf_segment *b) {
    return elf_page_floor(a->vaddr) < elf_segment_end(b) && elf_page_floor(b->vaddr) < elf_segment_end(a);
}

/* Check one PT_LOAD header against the image's size and the user address map. */
static inline bool elf_check_segment(const struct elf_phdr *ph, uint32_t image_size, struct elf_segment *out) {
    if (ph->p_filesz > ph->p_memsz) return false;
    if (ph->p_offset > image_size || ph->p_filesz > image_size - ph->p_offset) return false;

    /* p_align is 0, 1 or a power of two; above 1, p_vaddr == p_offset (mod p_align) */
    if (ph->p_align > 1 &&
        ((ph->p_align & (ph->p_align - 1)) != 0 ||
         (ph->p_vaddr & (ph->p_align - 1)) != (ph->p_offset & (ph->p_align - 1)))) return false;

    if (ph->p_vaddr < USER_CODE_BASE || ph->p_vaddr >= ARCH_USER_VADDR_MAX ||
        ph->p_memsz > ARCH_USER_VADDR_MAX - ph->p_vaddr) return false;

    /* A field at a time: this header is for the built-in tasks too, whose compiler must
     * find nothing to call memcpy() for. */
    out->vaddr = ph->p_vaddr;
    out->offset = ph->p_offset;
    out->filesz = ph->p_filesz;
    out->memsz = ph->p_memsz;
    out->rights = (uint16_t)(CAP_RIGHT_READ | ((ph->p_flags & PF_W) ? CAP_RIGHT_WRITE : 0) |
                             ((ph->p_flags & PF_X) ? CAP_RIGHT_EXEC : 0));
    return true;
}

/* Read and check the image's headers. On success `program` holds everything the load
 * needs: no segment shares a page with another or with the stack at its largest and the
 * page left free below that, and the entry point lies in a segment that may execute. */
static inline bool elf_parse(const struct exo_image *image, struct elf_program *program) {
    struct elf_ehdr eh;
    if (image->size < sizeof(eh) || !image->read(image->from, 0, &eh, sizeof(eh))) return false;

    if (eh.e_magic != ELF_MAGIC || eh.e_class != ARCH_ELF_CLASS || eh.e_data != ELFDATA2LSB ||
        eh.e_version != EV_CURRENT || eh.e_type != ET_EXEC ||
        eh.e_machine != ARCH_ELF_MACHINE) return false;
    if (eh.e_ehsize < sizeof(eh) || eh.e_phentsize != sizeof(struct elf_phdr) ||
        eh.e_phnum == 0 || eh.e_phnum > ELF_MAX_HEADERS || eh.e_phoff > image->size ||
        eh.e_phnum * sizeof(struct elf_phdr) > image->size - eh.e_phoff) return false;
    if (eh.e_entry < USER_CODE_BASE || eh.e_entry >= ARCH_USER_VADDR_MAX) return false;

    struct elf_segment stack;
    stack.vaddr = USER_STACK_VADDR - (uint64_t)USER_STACK_MAX_PAGES * ARCH_PAGE_SIZE;
    stack.memsz = (USER_STACK_MAX_PAGES + 1ULL) * ARCH_PAGE_SIZE; /* and one left free below it */
    bool entry_valid = false;
    program->entry = eh.e_entry;
    program->count = 0;
    program->pages = 0;
    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        struct elf_phdr ph;
        if (!image->read(image->from, (uint32_t)(eh.e_phoff + i * sizeof(ph)), &ph, sizeof(ph))) return false;
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;

        if (program->count == ELF_MAX_SEGMENTS) return false;
        struct elf_segment *segment = &program->segments[program->count];
        if (!elf_check_segment(&ph, image->size, segment) || elf_pages_overlap(segment, &stack)) return false;
        for (uint16_t j = 0; j < program->count; j++) {
            if (elf_pages_overlap(segment, &program->segments[j])) return false;
        }
        if ((segment->rights & CAP_RIGHT_EXEC) && eh.e_entry >= segment->vaddr &&
            eh.e_entry < segment->vaddr + segment->memsz) entry_valid = true;
        program->pages += (uint32_t)((elf_segment_end(segment) - elf_page_floor(segment->vaddr)) / ARCH_PAGE_SIZE);
        program->count++;
    }
    return entry_valid && program->pages < EXO_MAX_CAPS;
}

/* One page of a segment: a frame of the caller's own, empty as the kernel makes it, with
 * the bytes the file has for it, and then the new task's. It is filled at `window`. */
static inline bool elf_load_page(const struct exo_image *image, const struct elf_segment *segment,
                                 uint64_t page, exo_task_t task, uint64_t window) {
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (frame == EXO_INVALID_CAP) return false;

    uint64_t file_end = segment->vaddr + segment->filesz;
    uint64_t start = page > segment->vaddr ? page : segment->vaddr;
    uint64_t end   = page + ARCH_PAGE_SIZE < file_end ? page + ARCH_PAGE_SIZE : file_end;
    bool ok = true;
    if (end > start)
        ok = sys_cap_bind(frame, window, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == 0 &&
             image->read(image->from, (uint32_t)(segment->offset + (start - segment->vaddr)),
                         (void *)(uintptr_t)(window + (start - page)), (uint32_t)(end - start)) &&
             sys_cap_unbind(frame) == 0;
    if (ok && sys_task_map(task, frame, page, segment->rights) == 0) return true;
    sys_cap_revoke(frame);
    return false;
}

/* Start the program in `image` as a task called `name`, under the identity given, or the
 * caller's own (uid EXO_OWN_IDENTITY). `window` is the address of a page the caller has
 * nothing at and the image's read function does not use. The task, or 0: the image is no
 * program of this machine's, or the caller has not the room or a task to spawn.
 *
 * It has the room its image takes and a stack of one page, and holds no time slice, so
 * that it runs only once it is given one or lent a turn: what else it is to have
 * (sys_allowance_give(), exo_give_time(), messages) can be given to it first. */
static inline exo_task_t exo_spawn(const struct exo_image *image, uint64_t window, const char *name,
                                   uint64_t uid, uint64_t gid) {
    struct elf_program program;
    if (!elf_parse(image, &program)) return 0;
    exo_task_t task = sys_task_create(name, uid, gid);
    if (!task) return 0;

    bool loaded = sys_allowance_give(task, program.pages, 0) == 0;
    for (uint16_t i = 0; loaded && i < program.count; i++) {
        const struct elf_segment *segment = &program.segments[i];
        for (uint64_t page = elf_page_floor(segment->vaddr); loaded && page < elf_segment_end(segment);
             page += ARCH_PAGE_SIZE)
            loaded = elf_load_page(image, segment, page, task, window);
    }
    if (loaded && sys_task_start(task, program.entry) == 0) return task;
    sys_task_drop(task);
    return 0;
}

/* ---- Images in memory and on the disk. One in a file is exo_file_image() (exo_file.h). */

static inline bool exo_memory_read(void *from, uint32_t offset, void *to, uint32_t length) {
    const uint8_t *source = (const uint8_t *)from + offset;
    for (uint32_t i = 0; i < length; i++) ((uint8_t *)to)[i] = source[i];
    return true;
}

static inline struct exo_image exo_memory_image(const void *bytes, uint32_t size) {
    return (struct exo_image){.read = exo_memory_read, .from = (void *)(uintptr_t)bytes, .size = size};
}

/* An image in a run of sectors, read through a page of the caller's. */
struct exo_sectors {
    cap_id_t disk;
    uint32_t lba;      /* where the run begins */
    uint32_t count;
    uint8_t *page;     /* mapped and the caller's to write */
    uint32_t held;     /* which page of the run is in it, counted from 1; 0 for none */
};

static inline bool exo_sectors_read(void *from, uint32_t offset, void *to, uint32_t length) {
    const uint32_t page_sectors = ARCH_PAGE_SIZE / SECTOR_SIZE;
    struct exo_sectors *run = from;
    for (uint32_t done = 0; done < length; done++) {
        uint32_t at = offset + done, page = at / ARCH_PAGE_SIZE;
        if (run->held != page + 1) {
            uint32_t first = page * page_sectors;
            if (first >= run->count) return false;
            uint32_t sectors = run->count - first < page_sectors ? run->count - first : page_sectors;
            run->held = 0;
            if (sys_disk_read(run->disk, run->lba + first, (uint8_t)sectors, run->page) != 0) return false;
            run->held = page + 1;
        }
        ((uint8_t *)to)[done] = run->page[at % ARCH_PAGE_SIZE];
    }
    return true;
}

#endif /* !_LIBOS_EXO_SPAWN_H_ */
