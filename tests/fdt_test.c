/* Host test of the device-tree reader: a tree built here token by token, read back, and
 * then damaged in the ways a reader must survive. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../adapters/arch/arch_common/fdt.c"
#include "fdt_builder.h"

/* The shape of the tree QEMU's RISC-V virt machine hands over, cut down. */
static void build(void) {
    fdt_build_start();
    begin("");
        prop_cells("#address-cells", (uint32_t[]){2}, 1);
        prop_cells("#size-cells", (uint32_t[]){2}, 1);
        emit(FDT_NOP);
        begin("memory@80000000");
            prop("device_type", "memory", 7);
            prop_cells("reg", (uint32_t[]){0, 0x80000000U, 0, 0x8000000}, 4);
        end();
        begin("cpus");
            prop_cells("timebase-frequency", (uint32_t[]){10000000}, 1);
            begin("cpu@0"); prop("riscv,isa", "rv64imac", 9); end();
            emit(FDT_NOP);
            begin("cpu@1"); prop("riscv,isa", "rv64gc", 7); end();
        end();
        begin("soc");
            prop("compatible", "simple-bus", 11);
            prop_cells("#address-cells", (uint32_t[]){2}, 1);
            begin("serial@10000000"); prop("compatible", "ns16550a", 9); end();
            begin("virtio_mmio@10001000"); prop("compatible", "virtio,mmio", 12); end();
            begin("plic@c000000"); prop("compatible", "sifive,plic-1.0.0\0riscv,plic0", 30); end();
            begin("virtio_mmio@10002000"); prop("compatible", "virtio,mmio", 12); end();
            begin("bus"); begin("virtio_mmio@10003000"); prop("compatible", "virtio,mmio", 12); end(); end();
        end();
        begin("chosen");
            prop("bootargs", "boot_vol=00112233445566778899aabbccddeeff", 42);
            prop("empty", "", 0);
        end();
        begin("reserved-memory");
            prop_cells("#address-cells", (uint32_t[]){2}, 1);
            begin("mmode_resv0@80000000");
                prop_cells("reg", (uint32_t[]){0, 0x80000000U, 0, 0x40000}, 4);
            end();
        end();
    end();
    reserve(0x80000000ULL, 0x40000);
    reserve(1ULL << 32, 0x1000);
    finish();
}

static void test_reads_the_tree(void) {
    struct fdt fdt;
    uint32_t len = 0;
    uint64_t number = 0, base = 0, size = 0;
    build();
    assert(fdt_open(&fdt, blob));

    int root = fdt_node(&fdt, "/");
    assert(root >= 0 && strcmp(fdt_name(&fdt, root), "") == 0);
    assert(fdt_cells(&fdt, root, "#address-cells", 9) == 2);
    assert(fdt_cells(&fdt, root, "#interrupt-cells", 9) == 9);

    /* A path component names a node with or without its unit address. */
    int memory = fdt_node(&fdt, "/memory");
    assert(memory >= 0 && memory == fdt_node(&fdt, "/memory@80000000"));
    assert(strcmp(fdt_name(&fdt, memory), "memory@80000000") == 0);
    assert(fdt_name_is(&fdt, memory, "memory") && !fdt_name_is(&fdt, memory, "mem"));
    const uint8_t *reg = fdt_property(&fdt, memory, "reg", &len);
    assert(reg && len == 16 && fdt_number(reg, 2) == 0x80000000ULL &&
           fdt_number(reg + 8, 2) == 0x8000000ULL && fdt_number(reg + 4, 1) == 0x80000000U);

    int cpus = fdt_node(&fdt, "/cpus");
    assert(fdt_property_number(&fdt, cpus, "timebase-frequency", &number) && number == 10000000);
    assert(!fdt_property_number(&fdt, cpus, "absent", &number));
    /* A property belongs to its own node, not to a child that has one of that name. */
    assert(!fdt_property(&fdt, cpus, "riscv,isa", &len));
    int cpu1 = fdt_node(&fdt, "/cpus/cpu@1");
    assert(cpu1 >= 0 && strcmp((const char *)fdt_property(&fdt, cpu1, "riscv,isa", &len), "rv64gc") == 0);
    assert(fdt_node(&fdt, "/cpus/cpu@2") == FDT_NONE && fdt_node(&fdt, "/cpu") == FDT_NONE &&
           fdt_node(&fdt, "/cpus/cpu@1/x") == FDT_NONE && fdt_node(&fdt, "cpus") == FDT_NONE);
    /* "/cpus/cpu" is the first of the two. */
    assert(fdt_node(&fdt, "/cpus/cpu") == fdt_node(&fdt, "/cpus/cpu@0"));

    const uint8_t *bootargs = fdt_property(&fdt, fdt_node(&fdt, "/chosen"), "bootargs", &len);
    assert(bootargs && len == 42 && memcmp(bootargs, "boot_vol=", 9) == 0);
    assert(fdt_property(&fdt, fdt_node(&fdt, "/chosen"), "empty", &len) && len == 0);
    /* Not a number: 42 bytes. */
    assert(!fdt_property_number(&fdt, fdt_node(&fdt, "/chosen"), "bootargs", &number));

    /* Children in order, and no further. */
    const char *const expected[] = {"memory@80000000", "cpus", "soc", "chosen", "reserved-memory"};
    int child = fdt_first_child(&fdt, root);
    for (unsigned i = 0; i < 5; i++, child = fdt_next_sibling(&fdt, child))
        assert(child >= 0 && strcmp(fdt_name(&fdt, child), expected[i]) == 0);
    assert(child == FDT_NONE && fdt_first_child(&fdt, memory) == FDT_NONE &&
           fdt_first_child(&fdt, FDT_NONE) == FDT_NONE && fdt_next_sibling(&fdt, FDT_NONE) == FDT_NONE);

    /* A node is compatible with each string of its list, whole strings only. */
    int soc = fdt_node(&fdt, "/soc"), plic = fdt_node(&fdt, "/soc/plic"), parent = FDT_NONE;
    assert(fdt_compatible(&fdt, plic, "riscv,plic0") && fdt_compatible(&fdt, plic, "sifive,plic-1.0.0"));
    assert(!fdt_compatible(&fdt, plic, "riscv,plic") && !fdt_compatible(&fdt, plic, "plic0") &&
           !fdt_compatible(&fdt, plic, "") && !fdt_compatible(&fdt, memory, "riscv,plic0") &&
           !fdt_compatible(&fdt, FDT_NONE, "riscv,plic0"));
    /* Every compatible node in the order of the tree, each with the node it lies in. */
    int first = fdt_next_compatible(&fdt, FDT_NONE, "virtio,mmio", &parent);
    assert(first == fdt_node(&fdt, "/soc/virtio_mmio@10001000") && parent == soc);
    int second = fdt_next_compatible(&fdt, first, "virtio,mmio", &parent);
    assert(second == fdt_node(&fdt, "/soc/virtio_mmio@10002000") && parent == soc);
    int third = fdt_next_compatible(&fdt, second, "virtio,mmio", &parent);
    assert(third == fdt_node(&fdt, "/soc/bus/virtio_mmio@10003000") && parent == fdt_node(&fdt, "/soc/bus"));
    assert(fdt_next_compatible(&fdt, third, "virtio,mmio", &parent) == FDT_NONE);
    assert(fdt_next_compatible(&fdt, FDT_NONE, "riscv,plic0", &parent) == plic && parent == soc);
    assert(fdt_next_compatible(&fdt, FDT_NONE, "simple-bus", &parent) == soc && parent == root);
    assert(fdt_next_compatible(&fdt, FDT_NONE, "nothing", &parent) == FDT_NONE);

    assert(fdt_reservation(&fdt, 0, &base, &size) && base == 0x80000000ULL && size == 0x40000);
    assert(fdt_reservation(&fdt, 1, &base, &size) && base == 1ULL << 32 && size == 0x1000);
    assert(!fdt_reservation(&fdt, 2, &base, &size));
}

/* Every header field that fdt_open() checks, one wrong at a time. */
static void test_refuses_a_bad_header(void) {
    struct fdt fdt;
    static const struct { uint32_t field; uint32_t value; } wrong[] = {
        {0, 0xfeedd00dU},   /* magic */
        {4, 39},            /* a blob smaller than its header */
        {8, FDT_BUILD_STRUCTS + 2},   /* a structure block that is not aligned */
        {8, 0x10000},       /* a structure block outside the blob */
        {12, 0x10000},      /* a strings block outside the blob */
        {16, 0x10000},      /* reservations outside the blob */
        {20, 16},           /* an older layout */
        {24, 18},           /* a layout only newer readers understand */
        {32, 0x10000},      /* strings longer than the blob */
        {36, 0x10000},      /* structures longer than the blob */
    };
    assert(!fdt_open(&fdt, 0));
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        build();
        put32(blob + wrong[i].field, wrong[i].value);
        if (fdt_open(&fdt, blob)) {
            fprintf(stderr, "accepted a header with field %u wrong\n", (unsigned)wrong[i].field);
            abort();
        }
    }
}

/* Whatever the blob holds, a read stays inside it: every one- and two-byte change to the
 * tree, and every truncation of it, read from a copy that ends where the blob does (the
 * sanitized build of this test reports a read past it). */
static unsigned read_everything(const uint8_t *copy) {
    struct fdt fdt;
    uint32_t len;
    uint64_t number, base, size;
    unsigned sum = 0; /* of every byte the reader hands back, so that each is read */
    if (!fdt_open(&fdt, copy)) return 0;
    static const char *const paths[] = {"/", "/memory", "/cpus", "/cpus/cpu@1", "/chosen",
                                        "/reserved-memory/mmode_resv0", "/soc/plic"};
    int parent, found = 0;
    for (int node = FDT_NONE; (node = fdt_next_compatible(&fdt, node, "virtio,mmio", &parent)) >= 0;)
        assert(++found < 1024);
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        int node = fdt_node(&fdt, paths[i]);
        static const char *const names[] = {"reg", "bootargs", "riscv,isa", "#address-cells"};
        for (const char *name = fdt_name(&fdt, node); *name; name++) sum += (uint8_t)*name;
        for (unsigned n = 0; n < sizeof(names) / sizeof(names[0]); n++) {
            const uint8_t *value = fdt_property(&fdt, node, names[n], &len);
            for (uint32_t b = 0; value && b < len; b++) sum += value[b];
        }
        (void)fdt_property_number(&fdt, node, "timebase-frequency", &number);
        unsigned children = 0;
        for (int child = fdt_first_child(&fdt, node); child >= 0;
             child = fdt_next_sibling(&fdt, child)) assert(++children < 1024);
    }
    for (uint32_t i = 0; fdt_reservation(&fdt, i, &base, &size); i++) assert(i < 1024);
    return sum;
}

static void test_survives_damage(void) {
    build();
    uint32_t size = be32(blob + 4);
    uint8_t *copy = malloc(size);
    assert(copy);
    for (uint32_t at = 0; at < size; at++) {
        static const uint8_t values[] = {0x00, 0x01, 0x03, 0x7f, 0x80, 0xff};
        for (unsigned v = 0; v < sizeof(values); v++) {
            memcpy(copy, blob, size);
            copy[at] = values[v];
            (void)read_everything(copy);
            if (at + 1 < size) {
                copy[at + 1] = values[v];
                (void)read_everything(copy);
            }
        }
    }
    free(copy);
    /* Cut short: the header still states the full size, so only a blob whose blocks
     * lie inside what is left may be read at all. A reader cannot know; this checks that
     * a tree whose header is honest about a smaller size is read safely. */
    for (uint32_t cut = FDT_HEADER_SIZE; cut < size; cut++) {
        uint8_t *shorter = malloc(cut);
        assert(shorter);
        memcpy(shorter, blob, cut);
        put32(shorter + 4, cut);
        (void)read_everything(shorter);
        free(shorter);
    }
}

/* A node name that runs to the last byte of the blob without a terminator. */
static void test_unterminated_name_at_the_end(void) {
    enum { STRUCTS_AT = FDT_HEADER_SIZE + 16, SIZE = STRUCTS_AT + 8 };
    uint8_t *tree = calloc(1, SIZE);
    assert(tree);
    const uint32_t header[] = {FDT_MAGIC, SIZE, STRUCTS_AT, FDT_HEADER_SIZE, FDT_HEADER_SIZE,
                               FDT_VERSION, 16, 0, 0, 8};
    for (unsigned i = 0; i < 10; i++) put32(tree + 4 * i, header[i]);
    put32(tree + STRUCTS_AT, FDT_BEGIN_NODE);
    memcpy(tree + STRUCTS_AT + 4, "abcd", 4);
    struct fdt fdt;
    assert(fdt_open(&fdt, tree));
    assert(fdt_node(&fdt, "/") == FDT_NONE && strcmp(fdt_name(&fdt, 0), "") == 0);
    free(tree);
}

int main(void) {
    test_reads_the_tree();
    test_unterminated_name_at_the_end();
    test_refuses_a_bad_header();
    test_survives_damage();
    puts("device tree reader tests passed");
    return 0;
}
