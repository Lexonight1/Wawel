/* Fuzz target for starting a program: any bytes at all as its ELF image. The sanitizers
 * report a read outside the image or a write outside a page; the harness holds each call
 * to the kernel's rules, and the checks below report a page the task must never be given,
 * whatever the image says. */
#include "../spawn_host.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    exo_task_t tid = spawn_image(data, size, MAX_PAGES);

    bool entry_executable = false;
    for (unsigned i = 0; i < MAX_PAGES; i++) {
        if (frames[i].state != GIVEN) continue;
        uint64_t page = frames[i].vaddr;
        assert(page + PAGE <= USER_STACK_VADDR - USER_STACK_MAX_PAGES * PAGE || page > USER_STACK_VADDR);
        assert(frames[i].rights & CAP_RIGHT_READ);
        assert(!(frames[i].rights & CAP_RIGHT_GRANT));
        if ((frames[i].rights & CAP_RIGHT_EXEC) && started_at >= page &&
            started_at < page + PAGE) entry_executable = true;
    }
    if (tid) assert(entry_executable && room_given == bound_count);
    return 0;
}

#ifdef FUZZ_SEED
/* Built with -DFUZZ_SEED, this file is also the program that writes what the fuzzer
 * starts from:  <program> <seed directory> <dictionary>
 *
 * The seed is the smallest program that is accepted, with no alignment to keep, so
 * that one changed field is likely to be the whole difference from a valid image. The
 * dictionary holds the addresses the checks compare against, as the eight
 * little-endian bytes an image holds them in: a fuzzer does not find a 64-bit boundary
 * by chance. Both come from the headers the code is built with. */
static void write_seed(const char *directory) {
    char path[512];
    assert(snprintf(path, sizeof(path), "%s/minimal.elf", directory) < (int)sizeof(path));
    struct { struct elf_ehdr header; struct elf_phdr segments[2]; uint8_t bytes[16]; }
        __attribute__((packed)) seed = {
        .header = {.e_magic = ELF_MAGIC, .e_class = ARCH_ELF_CLASS, .e_data = ELFDATA2LSB,
            .e_version = EV_CURRENT, .e_type = ET_EXEC, .e_machine = ARCH_ELF_MACHINE,
            .e_entry = USER_CODE_BASE, .e_phoff = sizeof(struct elf_ehdr),
            .e_ehsize = sizeof(struct elf_ehdr), .e_phentsize = sizeof(struct elf_phdr),
            .e_phnum = 2},
        .segments = {
            {.p_type = PT_LOAD, .p_flags = PF_R | PF_X, .p_offset = sizeof(seed) - 16,
             .p_vaddr = USER_CODE_BASE, .p_filesz = 8, .p_memsz = 8},
            {.p_type = PT_LOAD, .p_flags = PF_R | PF_W, .p_offset = sizeof(seed) - 8,
             .p_vaddr = USER_CODE_BASE + 2 * PAGE, .p_filesz = 8, .p_memsz = PAGE + 8},
        },
    };
    assert(spawn_image((const uint8_t *)&seed, sizeof(seed), MAX_PAGES) == TID);
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(&seed, sizeof(seed), 1, file) == 1 && fclose(file) == 0);
}

static void write_dictionary(const char *path) {
    const uint64_t boundaries[] = {USER_CODE_BASE, USER_STACK_VADDR - USER_STACK_MAX_PAGES * PAGE,
                                   USER_STACK_VADDR, ARCH_USER_VADDR_MAX};
    FILE *file = fopen(path, "w");
    assert(file);
    for (unsigned i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++) {
        for (int pages = -1; pages <= 1; pages++) {
            uint64_t address = boundaries[i] + (uint64_t)pages * PAGE;
            fputc('"', file);
            for (int byte = 0; byte < 8; byte++)
                fprintf(file, "\\x%02x", (unsigned)(address >> (8 * byte)) & 0xff);
            fputs("\"\n", file);
        }
    }
    assert(fclose(file) == 0);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    write_seed(argv[1]);
    write_dictionary(argv[2]);
    return 0;
}
#endif
