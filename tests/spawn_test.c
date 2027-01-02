/* Host test of starting a program from its ELF image (adapters/user/sdk/exo_spawn.h): what
 * is accepted, what the new task is given, that it is loaded from the headers that were
 * checked even if the image changes, and where an image may come from. */
#include "spawn_host.h"
#include "../adapters/user/sdk/exo_fs.h"

/* The filesystem service: one file, which is the image, read a chunk at a time. */
static uint32_t file_size;
static unsigned file_requests;
static bool file_fails;
static int fake_fs_rpc(exo_task_t fs, uint64_t scratch, uint32_t op, const char *name, uint32_t offset,
                       uint32_t in_size, const void *in, void *out, uint32_t out_cap, uint32_t *size, uint32_t *total);
#define exo_fs_rpc fake_fs_rpc
#include "../adapters/user/sdk/exo_file.h"

static uint8_t *image;         /* the ELF image under test */

/* A two-segment program: 5,000 bytes of code at USER_CODE_BASE, then 100 bytes of data
 * with 8,000 more of .bss two pages on. */
enum { CODE_OFFSET = 0x1000, CODE_SIZE = 5000, DATA_OFFSET = 0x3000, DATA_FILE = 100,
       DATA_MEMORY = 8100, IMAGE_SIZE = 0x4000 };
#define CODE_VADDR USER_CODE_BASE
#define DATA_VADDR (USER_CODE_BASE + 0x3000)
/* An offset far outside any image, in either class of file. */
#define FAR_AWAY ((elf_addr_t)0x7fff00007fff0000ULL)

static struct elf_ehdr *header(void) { return (struct elf_ehdr *)image; }
static struct elf_phdr *segment(unsigned i) {
    return (struct elf_phdr *)(image + sizeof(struct elf_ehdr)) + i;
}

static void build_image(void) {
    memset(image, 0, IMAGE_SIZE);
    *header() = (struct elf_ehdr){
        .e_magic = ELF_MAGIC, .e_class = ARCH_ELF_CLASS, .e_data = ELFDATA2LSB,
        .e_version = EV_CURRENT, .e_type = ET_EXEC, .e_machine = ARCH_ELF_MACHINE,
        .e_entry = CODE_VADDR + 16, .e_phoff = sizeof(struct elf_ehdr),
        .e_ehsize = sizeof(struct elf_ehdr), .e_phentsize = sizeof(struct elf_phdr),
        .e_phnum = 3,
    };
    *segment(0) = (struct elf_phdr){.p_type = PT_LOAD, .p_flags = PF_R | PF_X,
        .p_offset = CODE_OFFSET, .p_vaddr = CODE_VADDR, .p_filesz = CODE_SIZE,
        .p_memsz = CODE_SIZE, .p_align = 0x1000};
    *segment(1) = (struct elf_phdr){.p_type = 0x6474e551 /* GNU_STACK: not loaded */};
    *segment(2) = (struct elf_phdr){.p_type = PT_LOAD, .p_flags = PF_R | PF_W,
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

/* The program as build_image() describes it is what the task was given. */
static void assert_loaded_as_built(void) {
    assert(created == 1 && started == 1 && started_at == CODE_VADDR + 16);
    assert(bound_count == 4);  /* two pages of code, two of data and .bss */
    assert(room_given == 4);   /* and room for those and no more */
    assert(peak_own == 1);     /* a page at a time, however large the image */
    const uint16_t code = CAP_RIGHT_READ | CAP_RIGHT_EXEC, data = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    for (unsigned i = 0; i < 0x4000; i++) {
        int page = given(CODE_VADDR + (i & ~0xFFFU) + (i < 0x2000 ? 0 : DATA_VADDR - CODE_VADDR - 0x2000));
        assert(page >= 0 && frames[page].rights == (i < 0x2000 ? code : data));
        uint8_t expected = i < CODE_SIZE ? (uint8_t)(i * 3 + 1)
                         : i >= 0x2000 && i < 0x2000 + DATA_FILE ? (uint8_t)(200 - (i - 0x2000)) : 0;
        assert(frames[page].bytes[i % 0x1000] == expected);
    }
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
    segment(0)->p_offset = FAR_AWAY;
    segment(2)->p_vaddr = USER_STACK_VADDR;
    header()->e_phnum = 1;
    header()->e_phoff = FAR_AWAY;
}

/* The same image from a run of sectors: read a page at a time, in order, so each page of
 * it once, and the headers' page twice. */
static void test_from_sectors(void) {
    static uint8_t page[4096];
    disk_bytes = image;
    disk_first = 500;
    disk_count = IMAGE_SIZE / SECTOR_SIZE;
    struct exo_sectors run = {.disk = 77, .lba = 500, .count = disk_count, .page = page};
    struct exo_image from = {.read = exo_sectors_read, .from = &run, .size = IMAGE_SIZE};
    assert(spawn_from(&from, MAX_PAGES) == TID);
    assert_loaded_as_built();
    assert(disk_reads == 4);

    /* A run that ends within a page is read to its end and not beyond. */
    run.held = 0;
    run.count = disk_count = DATA_OFFSET / SECTOR_SIZE + 1;
    from.size = DATA_OFFSET + DATA_FILE;
    assert(spawn_from(&from, MAX_PAGES) == TID);
    assert_loaded_as_built();
    uint8_t byte;
    assert(!exo_sectors_read(&run, IMAGE_SIZE, &byte, 1));
    run.count = disk_count = 8;
    assert(exo_sectors_read(&run, 4095, &byte, 1) && !exo_sectors_read(&run, 4096, &byte, 1));

    /* A sector that cannot be read ends it, and what was in the page before is not
     * taken for it the next time. */
    run.count = disk_count = IMAGE_SIZE / SECTOR_SIZE;
    from.size = IMAGE_SIZE;
    disk_bad = 500 + CODE_OFFSET / SECTOR_SIZE + 3;
    assert(spawn_from(&from, MAX_PAGES) == 0 && dropped == 1 && !bound_count);
    assert(!exo_sectors_read(&run, CODE_OFFSET, &byte, 1));
    disk_bad = UINT32_MAX;
    assert(exo_sectors_read(&run, CODE_OFFSET, &byte, 1) && byte == 1);
}

static int fake_fs_rpc(exo_task_t fs, uint64_t scratch, uint32_t op, const char *name, uint32_t offset,
                       uint32_t in_size, const void *in, void *out, uint32_t out_cap, uint32_t *size, uint32_t *total) {
    assert(fs == 5 && scratch == 0x71000000 && op == FS_OP_READ && !strcmp(name, TASK_NAME) && !in_size && !in);
    file_requests++;
    if (file_fails) return -1;
    *total = file_size;
    *size = offset >= file_size ? 0 : file_size - offset < FS_MAX_CHUNK ? file_size - offset : FS_MAX_CHUNK;
    assert(*size <= out_cap);
    memcpy(out, image + offset, *size);
    return 0;
}

/* The same image from a file: its chunks are no pages, so a page of it is put together
 * from two. */
static void test_from_a_file(void) {
    static uint8_t page[4096];
    struct exo_file file = {.fs = 5, .scratch = 0x71000000, .name = TASK_NAME, .page = page};
    file_size = IMAGE_SIZE;
    assert(exo_file_open(&file) && file.size == IMAGE_SIZE && file_requests == 1);
    struct exo_image from = exo_file_image(&file);
    assert(from.size == IMAGE_SIZE && spawn_from(&from, MAX_PAGES) == TID);
    assert_loaded_as_built();
    assert(file_requests == 4);  /* of five chunks, one is the image's end, which nothing needs */

    /* Any part of it, in any order; what is held is not asked for again; none past its end. */
    static uint8_t all[IMAGE_SIZE];
    assert(exo_file_read(&file, 0, all, IMAGE_SIZE) && !memcmp(all, image, IMAGE_SIZE));
    for (uint32_t at = IMAGE_SIZE - 300; at < IMAGE_SIZE; at -= 777) {
        memset(all, 0xEE, 300);
        assert(exo_file_read(&file, at, all, 300) && !memcmp(all, image + at, 300));
    }
    assert(exo_file_read(&file, 100, all, 4));
    unsigned asked = file_requests;
    assert(exo_file_read(&file, 200, all, 4) && exo_file_read(&file, 0, all, 4) && file_requests == asked);
    assert(!exo_file_read(&file, IMAGE_SIZE - 1, all, 2) && !exo_file_read(&file, IMAGE_SIZE, all, 1));

    /* The service stops answering: what was held before is not taken for an answer. */
    assert(exo_file_read(&file, 0, all, 4));
    file_fails = true;
    assert(!exo_file_read(&file, FS_MAX_CHUNK, all, 4) && !exo_file_read(&file, FS_MAX_CHUNK, all, 4));
    assert(!exo_file_open(&file) && spawn_from(&from, MAX_PAGES) == 0 && !created);
    file_fails = false;

    /* The file becomes shorter while it is read: no program, and no end to wait for. */
    file_size = DATA_OFFSET;
    assert(exo_file_open(&file) && spawn_from(&from, MAX_PAGES) == 0 && dropped == 1);
    file_size = 0;
    assert(exo_file_open(&file) && !file.size && !exo_file_read(&file, 0, all, 1));
}

static unsigned reads_allowed;
static bool failing_read(void *from, uint32_t offset, void *to, uint32_t length) {
    assert(length <= 4096 && (uint64_t)offset + length <= IMAGE_SIZE); /* never past the image */
    if (!reads_allowed) return false;
    reads_allowed--;
    return exo_memory_read(from, offset, to, length);
}

/* An image that cannot be read to its end starts nothing, wherever the reading stops:
 * at a header, before there is a task, or at a page. */
static void test_from_a_reader_that_fails(void) {
    struct exo_image from = {.read = failing_read, .from = image, .size = IMAGE_SIZE};
    const unsigned headers = 1 + 3, pages = 3; /* the page of .bss alone is not read */
    for (unsigned allowed = 0; allowed < headers + pages; allowed++) {
        reads_allowed = allowed;
        assert(spawn_from(&from, MAX_PAGES) == 0 && created == (allowed >= headers));
    }
    reads_allowed = headers + pages;
    assert(spawn_from(&from, MAX_PAGES) == TID && !reads_allowed);
    assert_loaded_as_built();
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
    header()->e_class ^= ELFCLASS32 ^ ELFCLASS64;    assert_refused("the headers of the other class");
    header()->e_data = 2;                            assert_refused("its high bytes first");
    header()->e_version = 0;                         assert_refused("no version");
    header()->e_ehsize--;                            assert_refused("a header that is too short");
    header()->e_phentsize += 8;                      assert_refused("a wrong header size");
    header()->e_phoff = IMAGE_SIZE - 8;              assert_refused("headers past the end of the image");
    header()->e_entry = CODE_VADDR - 8;              assert_refused("an entry below user space");
    header()->e_entry = DATA_VADDR;                  assert_refused("an entry in a segment that cannot execute");
    segment(0)->p_filesz = CODE_SIZE + 1;            assert_refused("more file bytes than memory");
    segment(0)->p_offset = IMAGE_SIZE - 0x1000;      assert_refused("file bytes past the end of the image");
    segment(0)->p_offset = CODE_OFFSET + 8;          assert_refused("a segment out of step with its file offset");
    segment(0)->p_align = 0x3000;                    assert_refused("an alignment that is not a power of two");
    segment(2)->p_vaddr = USER_CODE_BASE - 0x2000;   assert_refused("a segment below user space");
    segment(2)->p_vaddr = ARCH_USER_VADDR_MAX - 0x1000; assert_refused("a segment running past user space");
    segment(2)->p_vaddr = USER_STACK_VADDR;          assert_refused("a segment on the stack page");
    segment(2)->p_vaddr = USER_STACK_VADDR - (USER_STACK_MAX_PAGES - 1) * PAGE;
                                                     assert_refused("a segment where the stack may grow");
    segment(2)->p_vaddr = USER_STACK_VADDR - USER_STACK_MAX_PAGES * PAGE;
                                                     assert_refused("a segment on the page kept free below the stack");
    segment(2)->p_vaddr = USER_STACK_VADDR - (USER_STACK_MAX_PAGES + 1) * PAGE;
                                                     assert_refused("a segment that runs onto that page");
    segment(2)->p_vaddr = USER_STACK_VADDR - (USER_STACK_MAX_PAGES + 2) * PAGE;
    assert(spawn() == TID);                          /* it ends right below */
    segment(2)->p_vaddr = USER_STACK_VADDR + PAGE;
    assert(spawn() == TID);                          /* and may begin right above */
    build_image();
    segment(2)->p_vaddr = CODE_VADDR + 0x1000;       assert_refused("two segments on one page");
    for (unsigned i = 3; i < 3 + ELF_MAX_SEGMENTS; i++)
        *segment(i) = (struct elf_phdr){.p_type = PT_LOAD, .p_flags = PF_R,
            .p_offset = 0x3000, .p_vaddr = USER_CODE_BASE + 0x100000 + i * 0x1000ULL,
            .p_filesz = 8, .p_memsz = 8, .p_align = 0x1000};
    header()->e_phnum = 3 + ELF_MAX_SEGMENTS;        assert_refused("more segments than the loader keeps");
    segment(0)->p_type = segment(2)->p_type = 0;     assert_refused("nothing to load");
    header()->e_phnum = ELF_MAX_HEADERS + 1;         assert_refused("more headers than are looked through");
    header()->e_phnum = ELF_MAX_HEADERS;             /* as many as that, all but three empty */
    assert(spawn() == TID);
    build_image();
    /* An image that ends within its header, in memory that ends there too. */
    uint8_t *stub = malloc(sizeof(struct elf_ehdr) - 1);
    memcpy(stub, image, sizeof(struct elf_ehdr) - 1);
    assert(spawn_image(stub, sizeof(struct elf_ehdr) - 1, MAX_PAGES) == 0);
    free(stub);
    assert(spawn_image(image, 0, MAX_PAGES) == 0);

    /* A segment that begins within a page: its bytes are where its address says, and the
     * rest of the page is empty. */
    segment(2)->p_vaddr = DATA_VADDR + 0x234;
    segment(2)->p_offset = DATA_OFFSET + 0x234;
    for (unsigned i = 0; i < DATA_FILE; i++) image[DATA_OFFSET + 0x234 + i] = (uint8_t)(i + 1);
    assert(spawn() == TID);
    for (unsigned i = 0; i < 0x1000; i++) {
        uint8_t expected = i >= 0x234 && i < 0x234 + DATA_FILE ? (uint8_t)(i - 0x234 + 1) : 0;
        assert(frames[given(DATA_VADDR)].bytes[i] == expected);
    }
    build_image();

    /* An image of more pages than the capability table has slots is refused before any
     * task is made for it; one page fewer is asked for, and left to the spawner's room. */
    segment(2)->p_memsz = (uint64_t)(EXO_MAX_CAPS - 2) * 0x1000;
    assert_refused("more pages than there are capabilities");
    segment(2)->p_memsz = (uint64_t)(EXO_MAX_CAPS - 3) * 0x1000;
    assert(spawn_with(0) == 0 && created == 1 && room_given == EXO_MAX_CAPS - 1 && dropped == 1);
    build_image();

    /* The spawner has no room to give, no frame left half way, or is refused the start:
     * the half-built task is ended. */
    refuse_room = true;
    assert(spawn() == 0 && dropped == 1 && bound_count == 0);
    refuse_room = false;
    assert(spawn_with(3) == 0 && dropped == 1 && bound_count == 3);
    refuse_start = true;
    assert(spawn() == 0 && dropped == 1);
    refuse_start = false;

    /* Headers rewritten after the check change nothing: the loader works from its own
     * copy of what it checked. */
    tamper = swap_headers;
    assert(spawn() == TID);
    tamper = 0;
    build_image();
    assert_loaded_as_built();

    test_from_sectors();
    test_from_a_file();
    test_from_a_reader_that_fails();
    free(image);
    puts("program start tests passed");
    return 0;
}
