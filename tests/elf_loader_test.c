/* Host test of the ELF loader: what it accepts, what it maps, and that it loads from the
 * headers it checked even if the image changes under it. */
#include "elf_loader_host.h"

static uint8_t *image;         /* the ELF image under test */

/* A two-segment program: 5,000 bytes of code at USER_CODE_BASE, then 100 bytes of data
 * with 8,000 more of .bss two pages on. */
enum { CODE_OFFSET = 0x1000, CODE_SIZE = 5000, DATA_OFFSET = 0x3000, DATA_FILE = 100,
       DATA_MEMORY = 8100, IMAGE_SIZE = 0x4000 };
#define CODE_VADDR USER_CODE_BASE
#define DATA_VADDR (USER_CODE_BASE + 0x3000)

static struct elf64_ehdr *header(void) { return (struct elf64_ehdr *)image; }
static struct elf64_phdr *segment(unsigned i) {
    return (struct elf64_phdr *)(image + sizeof(struct elf64_ehdr)) + i;
}

static void build_image(void) {
    memset(image, 0, IMAGE_SIZE);
    *header() = (struct elf64_ehdr){
        .e_magic = ELF_MAGIC, .e_class = ELFCLASS64, .e_data = ELFDATA2LSB,
        .e_version = EV_CURRENT, .e_type = ET_EXEC, .e_machine = ARCH_ELF_MACHINE,
        .e_entry = CODE_VADDR + 16, .e_phoff = sizeof(struct elf64_ehdr),
        .e_ehsize = sizeof(struct elf64_ehdr), .e_phentsize = sizeof(struct elf64_phdr),
        .e_phnum = 3,
    };
    *segment(0) = (struct elf64_phdr){.p_type = PT_LOAD, .p_flags = PF_R | PF_X,
        .p_offset = CODE_OFFSET, .p_vaddr = CODE_VADDR, .p_filesz = CODE_SIZE,
        .p_memsz = CODE_SIZE, .p_align = 0x1000};
    *segment(1) = (struct elf64_phdr){.p_type = 0x6474e551 /* GNU_STACK: not loaded */};
    *segment(2) = (struct elf64_phdr){.p_type = PT_LOAD, .p_flags = PF_R | PF_W,
        .p_offset = DATA_OFFSET, .p_vaddr = DATA_VADDR, .p_filesz = DATA_FILE,
        .p_memsz = DATA_MEMORY, .p_align = 0x1000};
    for (unsigned i = 0; i < CODE_SIZE; i++) image[CODE_OFFSET + i] = (uint8_t)(i * 3 + 1);
    for (unsigned i = 0; i < DATA_FILE; i++) image[DATA_OFFSET + i] = (uint8_t)(200 - i);
}

/* Load the image with `frames` frames of memory left to allocate. */
static exo_task_t spawn_with(unsigned frames) {
    return spawn_image(image, IMAGE_SIZE, frames);
}

static exo_task_t spawn(void) {
    return spawn_with(MAX_PAGES);
}

/* The program as build_image() describes it is what got mapped. */
static void assert_loaded_as_built(void) {
    assert(created == 1 && activated == 1 && aborted == 0 && created_entry == CODE_VADDR + 16);
    assert(bound_count == 4); /* two pages of code, two of data and .bss */
    assert(created_caps == 5); /* and room asked of the spawner for those and the stack */
    const uint16_t code = CAP_RIGHT_READ | CAP_RIGHT_EXEC, data = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    assert(bound[0].vaddr == CODE_VADDR && bound[0].rights == code);
    assert(bound[1].vaddr == CODE_VADDR + 0x1000 && bound[1].rights == code);
    assert(bound[2].vaddr == DATA_VADDR && bound[2].rights == data);
    assert(bound[3].vaddr == DATA_VADDR + 0x1000 && bound[3].rights == data);
    for (unsigned i = 0; i < 0x2000; i++)
        assert((bound[i / 0x1000].frame)[i % 0x1000] == (i < CODE_SIZE ? (uint8_t)(i * 3 + 1) : 0));
    for (unsigned i = 0; i < 0x2000; i++)
        assert((bound[2 + i / 0x1000].frame)[i % 0x1000] == (i < DATA_FILE ? (uint8_t)(200 - i) : 0));
}

static void assert_refused(const char *what) {
    if (spawn() != 0 || created != 0 || bound_count != 0) {
        fprintf(stderr, "accepted an image with %s\n", what);
        abort();
    }
    build_image();
}

/* What another task could do to a shared buffer between the check and the load: point
 * the code segment's bytes far outside the image and move the data segment onto the
 * stack page. */
static void swap_headers(void) {
    segment(0)->p_offset = 0x7fff00000000ULL;
    segment(2)->p_vaddr = USER_STACK_VADDR;
    header()->e_phnum = 1;
    header()->e_phoff = 0x7fff00000000ULL;
}

int main(void) {
    image = aligned_alloc(4096, IMAGE_SIZE);
    assert(image);
    build_image();
    assert(spawn() == TID);
    assert_loaded_as_built();

    /* Every check the loader makes, one broken field at a time. */
    header()->e_magic ^= 1;                          assert_refused("a bad magic number");
    header()->e_machine ^= 1;                        assert_refused("another machine's code");
    header()->e_type = 3;                            assert_refused("a type other than ET_EXEC");
    header()->e_phnum = 0;                           assert_refused("no program headers");
    header()->e_phentsize = 32;                      assert_refused("a wrong header size");
    header()->e_phoff = IMAGE_SIZE - 8;              assert_refused("headers past the end of the image");
    header()->e_entry = CODE_VADDR - 8;              assert_refused("an entry below user space");
    header()->e_entry = DATA_VADDR;                  assert_refused("an entry in a segment that cannot execute");
    segment(0)->p_filesz = CODE_SIZE + 1;            assert_refused("more file bytes than memory");
    segment(0)->p_offset = IMAGE_SIZE - 0x1000;      assert_refused("file bytes past the end of the image");
    segment(0)->p_offset = CODE_OFFSET + 8;          assert_refused("a segment out of step with its file offset");
    segment(0)->p_align = 0x3000;                    assert_refused("an alignment that is not a power of two");
    segment(2)->p_vaddr = USER_CODE_BASE - 0x1000;   assert_refused("a segment below user space");
    segment(2)->p_vaddr = ARCH_USER_VADDR_MAX - 0x1000; assert_refused("a segment running past user space");
    segment(2)->p_vaddr = USER_STACK_VADDR;          assert_refused("a segment on the stack page");
    segment(2)->p_vaddr = CODE_VADDR + 0x1000;       assert_refused("two segments on one page");
    for (unsigned i = 3; i < 3 + ELF_MAX_SEGMENTS; i++)
        *segment(i) = (struct elf64_phdr){.p_type = PT_LOAD, .p_flags = PF_R,
            .p_offset = 0x3000, .p_vaddr = USER_CODE_BASE + 0x100000 + i * 0x1000ULL,
            .p_filesz = 8, .p_memsz = 8, .p_align = 0x1000};
    header()->e_phnum = 3 + ELF_MAX_SEGMENTS;        assert_refused("more segments than the loader keeps");
    assert(spawn_image(image, sizeof(struct elf64_ehdr) - 1, MAX_PAGES) == 0);
    assert(spawn_image(0, IMAGE_SIZE, MAX_PAGES) == 0);

    /* An image of more pages than the capability table has slots is refused before any
     * task is made for it; one page fewer is asked for, and left to the spawner's room. */
    segment(2)->p_memsz = (uint64_t)(EXO_MAX_CAPS - 2) * 0x1000;
    assert_refused("more pages than there are capabilities");
    segment(2)->p_memsz = (uint64_t)(EXO_MAX_CAPS - 3) * 0x1000;
    assert(spawn_with(0) == 0 && created == 1 && created_caps == EXO_MAX_CAPS && aborted == 1);
    build_image();

    /* A frame that cannot be allocated abandons the half-built task. */
    assert(spawn_with(3) == 0 && aborted == 1 && activated == 0 && bound_count == 3);

    /* Headers rewritten after the check change nothing: the loader works from its own
     * copy of what it checked. */
    tamper = swap_headers;
    assert(spawn() == TID);
    tamper = 0;
    build_image();
    assert_loaded_as_built();

    for (unsigned i = 0; i < bound_count; i++) free((void *)(uintptr_t)bound[i].frame);
    free(image);
    puts("ELF loader tests passed");
    return 0;
}
