/* Host test of what a machine with a device tree makes of its virtio transports: which
 * are disks, which the kernel keeps (tree_storage.c), and which are devices a task may
 * drive (tree_devices.c), behind the serial port in the same list. The tree is QEMU's ARM machine in small: transports 0x200
 * apart, eight to a page, so that none but the first starts one. The transports are a
 * model: every register read comes here. */
#define VIRTIO_UNIT_TEST
#include <assert.h>
#include <stdio.h>
#include "../adapters/arch/arch_common/fdt.c"
#include "fdt_builder.h"
#include "../adapters/arch/arch_common/tree_storage.c"
#include "../adapters/arch/arch_common/tree_devices.c"

/* A transport of the model: where its registers are, what answers there, and which line
 * the tree names for it. */
enum { NOT_VIRTIO = 0xFFFF, LEGACY_DISK = 0xFFFE };
struct transport {
    uint64_t registers;
    uint32_t device; /* a virtio device ID, 0 for a transport with no device, or one of the two above */
    uint32_t line;   /* 0: the tree names none */
};
#define PAGE 0x0A003000ULL
static const struct transport machine[] = {
    {PAGE + 0x000, 0, 0x30},
    {PAGE + 0x200, VIRTIO_DEVICE_GPU, 0x31},
    {PAGE + 0x400, VIRTIO_DEVICE_INPUT, 0x32},
    {PAGE + 0x600, VIRTIO_DEVICE_INPUT, 0},      /* a device that cannot interrupt */
    {PAGE + 0x800, NOT_VIRTIO, 0x34},
    {PAGE + 0xA00, VIRTIO_DEVICE_BLOCK, 0x35},
    {USER_CODE_BASE, VIRTIO_DEVICE_INPUT, 0x36}, /* registers the kernel has not mapped */
    {PAGE + 0xC02, VIRTIO_DEVICE_INPUT, 0x37},   /* registers no 32-bit word starts at */
    {PAGE + 0xE00, 1, 0x38},                     /* a network card: a kind the list has no name for */
};
static const struct transport *transports;
static unsigned transport_count;

static const struct transport *transport_at(volatile uint32_t *registers) {
    for (unsigned i = 0; i < transport_count; i++)
        if (transports[i].registers == (uint64_t)(uintptr_t)registers) return &transports[i];
    assert(!"a register was read where the tree lists no transport");
    return 0;
}

uint32_t virtio_test_read(volatile uint32_t *registers, uint32_t offset) {
    const struct transport *transport = transport_at(registers);
    if (offset == REG_MAGIC) return transport->device == NOT_VIRTIO ? 0 : VIRTIO_MAGIC;
    assert(offset == REG_DEVICE_ID);
    return transport->device == LEGACY_DISK ? VIRTIO_DEVICE_BLOCK : transport->device;
}

void virtio_test_write(volatile uint32_t *registers, uint32_t offset, uint32_t value) {
    (void)registers; (void)offset; (void)value;
    assert(!"looking for devices writes no register");
}

/* The serial port the tree has, which each test may make another: what it is called, its
 * "reg" property (two cells of address, two of size) and its line. */
static struct { const char *compatible; uint32_t reg[4]; uint32_t reg_bytes, line; } port;
static void usual_port(void) {
    port.compatible = "arm,pl011";
    memcpy(port.reg, (uint32_t[]){0, 0x09000000, 0, 0x1000}, sizeof(port.reg));
    port.reg_bytes = sizeof(port.reg);
    port.line = 0x21;
}

/* The tree: the transports as children of the root, among nodes that are none. */
static struct fdt tree;
static bool tree_readable;
const struct fdt *machine_fdt(void) { return tree_readable ? &tree : 0; }

static void build(const struct transport *list, unsigned count) {
    transports = list;
    transport_count = count;
    fdt_build_start();
    begin("");
        prop_cells("#address-cells", (uint32_t[]){2}, 1);
        prop_cells("#size-cells", (uint32_t[]){2}, 1);
        begin("pl011@9000000");
            prop("compatible", port.compatible, (uint32_t)strlen(port.compatible) + 1);
            if (port.reg_bytes) prop_cells("reg", port.reg, port.reg_bytes / 4);
            if (port.line) prop_cells("interrupts", &port.line, 1);
        end();
        for (unsigned i = 0; i < count; i++) {
            begin("virtio_mmio");
                prop("compatible", "virtio,mmio", 12);
                prop_cells("reg", (uint32_t[]){(uint32_t)(list[i].registers >> 32),
                                                 (uint32_t)list[i].registers, 0, 0x200}, 4);
                if (list[i].line) prop_cells("interrupts", &list[i].line, 1);
            end();
        }
    end();
    finish();
    tree_readable = fdt_open(&tree, blob);
    assert(tree_readable);
}

/* The architecture's parts, and the block layer and the disk driver as the search
 * sees them. */
uint32_t machine_interrupt_line(const struct fdt *fdt, int node) {
    uint64_t line = 0;
    return fdt_property_number(fdt, node, "interrupts", &line) ? (uint32_t)line : 0;
}

const struct machine_serial machine_serial = {"arm,pl011", EXO_DEVICE_SERIAL_PL011};
static exo_task_t task_gone;
void virtio_task_queue_task_exit(exo_task_t task) { task_gone = task; }

/* The controller lets any line through that it is asked for, line 0 included: that a
 * disk without a line stays polled is the search's rule, not the controller's. It can
 * be told to refuse once. */
static uint32_t opened_line;
static bool refuse_next;
bool arch_irq_line_open(uint32_t line) {
    opened_line = line;
    bool refused = refuse_next;
    refuse_next = false;
    return !refused;
}

static unsigned candidates, incomplete, uninspectable, probes, served, unexamined_said;
static void *candidate_ctx[BLOCK_MAX_CANDIDATES];
bool block_candidate_add(const struct block_ops *ops, void *ctx) {
    assert(ops == &((struct virtio_blk *)ctx)->ops && candidates < BLOCK_MAX_CANDIDATES);
    candidate_ctx[candidates++] = ctx;
    return true;
}
void block_candidates_mark_incomplete(void) { incomplete++; }
void block_report_uninspectable(void) { uninspectable++; }
void kprint(const char *text) { if (strstr(text, "could not be examined")) unexamined_said++; }
void kprint_hex(uint64_t value) { (void)value; }

enum virtio_blk_probe virtio_blk_probe(struct virtio_blk *dev, volatile uint32_t *registers) {
    const struct transport *transport = transport_at(registers);
    probes++;
    dev->registers = registers;
    if (transport->device == LEGACY_DISK) return VIRTIO_BLK_UNUSABLE;
    return transport->device == VIRTIO_DEVICE_BLOCK ? VIRTIO_BLK_READY : VIRTIO_BLK_ABSENT;
}
void virtio_blk_interrupt(struct virtio_blk *dev) {
    assert(dev == candidate_ctx[0]);
    served++;
}

static void discover(const struct transport *list, unsigned count) {
    candidates = incomplete = uninspectable = probes = served = unexamined_said = opened_line = 0;
    build(list, count);
    arch_storage_discover(0);
}

/* The kernel's disks: every transport it can read is asked, a disk is kept, and one it
 * could not ask makes the search incomplete, which stops the boot. */
static void test_disks(void) {
    discover(machine, sizeof(machine) / sizeof(machine[0]));
    assert(probes == 7);                 /* all but the two whose registers it cannot read */
    assert(candidates == 1 && ((struct virtio_blk *)candidate_ctx[0])->registers ==
           (volatile uint32_t *)(uintptr_t)(PAGE + 0xA00));  /* which does not start a page */
    assert(incomplete == 2 && unexamined_said == 2 && uninspectable == 0);

    /* The disk's interrupt: let through at the architecture's controller on the line the
     * tree names, served for that line and no other, and for one disk only. */
    struct virtio_blk *disk = candidate_ctx[0];
    assert(!machine_disk_interrupt(0x35));
    /* A controller that refuses the line leaves the disk polled, and free to be asked again. */
    refuse_next = true;
    assert(!virtio_blk_listen(disk) && opened_line == 0x35 && !machine_disk_interrupt(0x35));
    assert(virtio_blk_listen(disk) && opened_line == 0x35);
    assert(machine_disk_interrupt(0x35) && served == 1);
    assert(!machine_disk_interrupt(0x31) && !machine_disk_interrupt(0) && served == 1);
    assert(!virtio_blk_listen(disk));

    /* A disk the driver cannot drive is reported, not passed over. */
    static const struct transport legacy[] = {{PAGE, LEGACY_DISK, 0x30}, {PAGE + 0x200, VIRTIO_DEVICE_BLOCK, 0}};
    discover(legacy, 2);
    assert(candidates == 1 && uninspectable == 1 && incomplete == 0);
    /* A disk without a line stays polled. */
    assert(!virtio_blk_listen(candidate_ctx[0]) && opened_line == 0 && !machine_disk_interrupt(0));

    /* One disk more than the block layer keeps apart: not examined, and said so. */
    struct transport many[BLOCK_MAX_CANDIDATES + 1];
    for (unsigned i = 0; i <= BLOCK_MAX_CANDIDATES; i++)
        many[i] = (struct transport){PAGE + 0x200 * i, VIRTIO_DEVICE_BLOCK, 0x30 + i};
    discover(many, BLOCK_MAX_CANDIDATES + 1);
    assert(candidates == BLOCK_MAX_CANDIDATES && probes == BLOCK_MAX_CANDIDATES && incomplete == 1);

    /* No tree, no disks, and nothing read. */
    tree_readable = false;
    candidates = probes = 0;
    arch_storage_discover(0);
    assert(candidates == 0 && probes == 0);
}

/* The devices for tasks: what answers as a virtio device, is not a disk, and can
 * interrupt. In the tree's order, each with its registers' own address and its line. */
static void test_devices_for_tasks(void) {
    build(machine, sizeof(machine) / sizeof(machine[0]));
    struct exo_device device;
    unsigned looked_at = 0;
    assert(virtio_device_next(&looked_at, &device));
    assert(device.kind == EXO_DEVICE_VIRTIO_GPU && device.registers == PAGE + 0x200 && device.irq_line == 0x31);
    assert(looked_at == 2);
    assert(virtio_device_next(&looked_at, &device));
    assert(device.kind == EXO_DEVICE_VIRTIO_INPUT && device.registers == PAGE + 0x400 && device.irq_line == 0x32);
    /* Not the device without a line, not what is no virtio transport, not the disk, not
     * the two whose registers the kernel cannot read. The last is a virtio device of no
     * kind the list names, and is listed as that. Then every transport has been looked at. */
    assert(virtio_device_next(&looked_at, &device));
    assert(device.kind == EXO_DEVICE_VIRTIO_MMIO && device.registers == PAGE + 0xE00 && device.irq_line == 0x38);
    assert(looked_at == 9);
    assert(!virtio_device_next(&looked_at, &device) && looked_at == 9);
    assert(!virtio_device_next(&looked_at, &device));

    /* Asked again from the start, the same two; from the middle, the second alone. */
    looked_at = 0;
    assert(virtio_device_next(&looked_at, &device) && device.registers == PAGE + 0x200);
    looked_at = 2;
    assert(virtio_device_next(&looked_at, &device) && device.registers == PAGE + 0x400);

    static const struct transport disks_only[] = {{PAGE, VIRTIO_DEVICE_BLOCK, 0x30}, {PAGE + 0x200, 0, 0x31}};
    build(disks_only, 2);
    looked_at = 0;
    assert(!virtio_device_next(&looked_at, &device) && looked_at == 2);

    tree_readable = false;
    looked_at = 0;
    assert(!virtio_device_next(&looked_at, &device) && looked_at == 0);
}

/* The whole list, as the syscall layer asks for it: the serial port first and once, and
 * then every virtio device. */
static unsigned list_devices(struct exo_device *out, unsigned room) {
    unsigned cursor = 0, count = 0;
    while (arch_device_next(&cursor, &out[count])) assert(++count < room);
    assert(!arch_device_next(&cursor, &out[count])); /* and it stays at its end */
    return count;
}

static void build_port(void) {
    build(machine, sizeof(machine) / sizeof(machine[0]));
}

static void test_list(void) {
    struct exo_device list[8];
    usual_port();
    build_port();
    assert(list_devices(list, 8) == 4);
    assert(list[0].kind == EXO_DEVICE_SERIAL_PL011 && list[0].registers == 0x09000000 && list[0].irq_line == 0x21);
    assert(list[1].kind == EXO_DEVICE_VIRTIO_GPU && list[1].registers == PAGE + 0x200);
    assert(list[2].kind == EXO_DEVICE_VIRTIO_INPUT && list[3].kind == EXO_DEVICE_VIRTIO_MMIO);

    /* A port without a line is the kernel's console and no task's: nobody could be woken
     * by it. The devices behind it are listed all the same. */
    uint64_t registers;
    uint32_t line = 1;
    port.line = 0;
    build_port();
    assert(machine_serial_port(&registers, &line) && registers == 0x09000000 && line == 0);
    assert(list_devices(list, 8) == 3 && list[0].kind == EXO_DEVICE_VIRTIO_GPU);

    /* Ports that are none for this kernel: one that does not start a page, one where the
     * kernel has no devices mapped, one at address 0, one whose registers the tree does
     * not say or says half, and one of another kind. */
    static const uint32_t bad[][2] = {{0, 0x09000200}, {0, USER_CODE_BASE}, {1, 0x09000000}, {0, 0}};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        usual_port();
        port.reg[0] = bad[i][0];
        port.reg[1] = bad[i][1];
        build_port();
        assert(!machine_serial_port(&registers, &line));
        assert(list_devices(list, 8) == 3);
    }
    for (uint32_t bytes = 0; bytes <= 4; bytes += 4) {
        usual_port();
        port.reg_bytes = bytes;
        build_port();
        assert(!machine_serial_port(&registers, &line));
    }
    usual_port();
    port.compatible = "ns16550a";
    build_port();
    assert(!machine_serial_port(&registers, &line) && list_devices(list, 8) == 3);

    usual_port();
    build_port();
    tree_readable = false;
    assert(!machine_serial_port(&registers, &line) && list_devices(list, 8) == 0);

    arch_devices_task_exit(7);
    assert(task_gone == 7);
}

int main(void) {
    usual_port();
    (void)reserve; /* the builder's, for a tree with reservations: this one has none */
    test_disks();
    test_devices_for_tasks();
    test_list();
    puts("Device-tree virtio device tests passed");
    return 0;
}
