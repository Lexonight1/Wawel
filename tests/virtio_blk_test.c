/* Host test of the virtio block driver against a model of the device: the memory-mapped
 * transport's registers, one split virtqueue, and a disk in memory. The model checks what
 * the driver does at each step of the handshake and the shape of every chain it is given,
 * can hold requests and return them in any order, and can be told to misbehave. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIRTIO_UNIT_TEST
/* Waits of four clock readings: the clock below ticks when read. */
#define VIRTIO_BLK_TIMEOUT_US 4ULL
#define VIRTIO_RESET_US 4ULL
#include "../adapters/virtio/virtio_blk.c"

enum { DISK_SECTORS = EXOFS_DATA_LBA + 16 }; /* the beginning of the second area too */

/* The device. */
static struct virtio_device {
    uint32_t version, device_id, features[2], queue_max;   /* what it is */
    uint64_t capacity;                                      /* in sectors */
    uint32_t status, features_sel, driver_sel, accepted[2], queue_num, queue_ready, interrupt;
    uint64_t desc, avail, used;                             /* what the driver told it */
    uint16_t seen;                                          /* how far it has read the avail ring */
    uint16_t held[QUEUE_SIZE];                              /* chains it has taken and not returned */
    unsigned held_count;
    unsigned resets, flushes, requests;
    bool holds;        /* it returns a chain only when device_returns() says so */
    bool reset_hangs;  /* a reset leaves its status as it was */
    enum { ANSWERS, SILENT, REFUSES_FEATURES, IO_ERROR, SHORT_READ, NO_STATUS, WRONG_HEAD, IDLE_HEAD,
           NEEDS_RESET } behavior;
} device;
static uint8_t disk[DISK_SECTORS * SECTOR_SIZE];
static uint32_t registers_stand_in; /* the address the driver is given; never dereferenced */

static unsigned allocated;
static void *queue_memory;
uint64_t pmm_alloc_contiguous(size_t count) {
    assert(count == QUEUE_FRAMES && !queue_memory);
    queue_memory = aligned_alloc(4096, count * 4096);
    assert(queue_memory);
    memset(queue_memory, 0xA5, count * 4096);
    allocated += (unsigned)count;
    return (uint64_t)(uintptr_t)queue_memory;
}
void pmm_free_frame(uint64_t frame) {
    uintptr_t base = (uintptr_t)queue_memory;
    assert(queue_memory && frame >= base && frame < base + QUEUE_FRAMES * 4096 && frame % 4096 == 0);
    if (!--allocated) {
        free(queue_memory);
        queue_memory = 0;
    }
}
/* What a test does when it is done with a disk the probe set up. */
static void release(struct virtio_blk *dev) {
    for (unsigned i = 0; i < QUEUE_FRAMES; i++) pmm_free_frame(dev->queue_phys + i * 4096);
}
uint64_t arch_clock_us(void) { static uint64_t now; return now++; }
void arch_cpu_pause(void) {}
uint64_t arch_irq_save(void) { return 0; }
void arch_irq_restore(uint64_t flags) { (void)flags; }
void kprint(const char *text) { (void)text; }

/* The machine's part: whether the device's interrupt can be let through. */
static bool machine_listens;
static unsigned listening;
bool virtio_blk_listen(struct virtio_blk *dev) {
    (void)dev;
    if (machine_listens) listening++;
    return machine_listens;
}

/* The device does what the chain that starts at `head` asks and hands it back. */
static void device_serves(uint16_t head) {
    struct virtq_desc *desc = (struct virtq_desc *)(uintptr_t)device.desc;
    uint16_t *used = (uint16_t *)(uintptr_t)device.used;     /* flags, idx, then elements */
    struct virtq_used_elem *elements = (struct virtq_used_elem *)(used + 2);
    uint16_t slots = (uint16_t)(device.queue_num / 8);

    /* The header in the slot's own descriptor, then data unless it is a flush, then the
     * status byte in the slot's other descriptor. */
    assert(head < slots && desc[head].flags == DESC_NEXT && desc[head].len == 16);
    const uint32_t *header = (const uint32_t *)(uintptr_t)desc[head].addr;
    uint32_t type = header[0], written = 1, bytes = 0;
    uint64_t sector = (uint64_t)header[3] << 32 | header[2];
    uint8_t result = device.behavior == IO_ERROR ? 1 : BLK_S_OK;
    if (type == BLK_T_OUT && (device.features[0] & device.accepted[0] & BLK_F_RO)) result = 1;
    assert(header[1] == 0 && (type == BLK_T_IN || type == BLK_T_OUT || type == BLK_T_FLUSH));

    uint16_t index = desc[head].next;
    for (; desc[index].flags & DESC_NEXT; index = desc[index].next) {
        const struct virtq_desc *data = &desc[index];
        /* A data descriptor is none of the slots' own, and the device may write only what
         * the driver marked writable. */
        assert(index >= 2 * slots && index < device.queue_num && data->len && type != BLK_T_FLUSH);
        assert(data->flags == (DESC_NEXT | (type == BLK_T_IN ? DESC_WRITE : 0)));
        assert(sector * SECTOR_SIZE + bytes + data->len <= sizeof(disk));
        uint8_t *buffer = (uint8_t *)(uintptr_t)data->addr, *on_disk = disk + sector * SECTOR_SIZE + bytes;
        if (result == BLK_S_OK && type == BLK_T_IN) memcpy(buffer, on_disk, data->len);
        if (result == BLK_S_OK && type == BLK_T_OUT) memcpy(on_disk, buffer, data->len);
        bytes += data->len;
    }
    assert(index == slots + head && desc[index].len == 1 && desc[index].flags == DESC_WRITE);
    assert(bytes % SECTOR_SIZE == 0 && (type == BLK_T_FLUSH ? !bytes && !sector : bytes > 0));
    if (type == BLK_T_FLUSH) device.flushes++;
    if (result == BLK_S_OK && type == BLK_T_IN)
        written += device.behavior == SHORT_READ ? bytes - SECTOR_SIZE : bytes;
    /* A device that hands a chain back without having written its status did not answer. */
    if (device.behavior != NO_STATUS) *(uint8_t *)(uintptr_t)desc[index].addr = result;

    /* The wrong head is beyond every slot, and a busy slot's number modulo their count:
     * a driver that only reduced it would take it for that slot's chain. */
    uint32_t id = device.behavior == WRONG_HEAD ? head + 2U * MAX_SLOTS
                : device.behavior == IDLE_HEAD ? head + 1U : head;
    elements[used[1] % device.queue_num] = (struct virtq_used_elem){id, written};
    used[1]++;
    device.interrupt |= INTERRUPT_USED;
}

/* The device hands back the chain it took as number `position` of those it still holds. */
static void device_returns(unsigned position) {
    assert(position < device.held_count);
    uint16_t head = device.held[position];
    memmove(&device.held[position], &device.held[position + 1],
            (--device.held_count - position) * sizeof(device.held[0]));
    device_serves(head);
}

/* The driver said the queue has something new: the device takes it. */
static void device_takes_queue(void) {
    uint16_t *avail = (uint16_t *)(uintptr_t)device.avail;   /* flags, idx, ring[] */
    assert(device.status & STATUS_DRIVER_OK);
    while (device.seen != avail[1]) {
        assert(device.held_count < QUEUE_SIZE);
        device.held[device.held_count++] = avail[2 + device.seen++ % device.queue_num];
        device.requests++;
    }
    while (!device.holds && device.behavior != SILENT && device.held_count) device_returns(0);
}

uint32_t virtio_test_read(volatile uint32_t *registers, uint32_t offset) {
    assert(registers == &registers_stand_in);
    switch (offset) {
    case REG_MAGIC: return VIRTIO_MAGIC;
    case REG_VERSION: return device.version;
    case REG_DEVICE_ID: return device.device_id;
    case REG_DEVICE_FEATURES: return device.features[device.features_sel];
    case REG_QUEUE_NUM_MAX: return device.queue_max;
    case REG_QUEUE_READY: return device.queue_ready;
    case REG_INTERRUPT_STATUS: return device.interrupt;
    /* A device that fails does so once it is in use. */
    case REG_STATUS: return device.status | (device.behavior == NEEDS_RESET &&
                                             (device.status & STATUS_DRIVER_OK) ? STATUS_NEEDS_RESET : 0);
    case REG_CONFIG_CAPACITY: return (uint32_t)device.capacity;
    case REG_CONFIG_CAPACITY + 4: return (uint32_t)(device.capacity >> 32);
    default: fprintf(stderr, "read of register %#x\n", offset); abort();
    }
}

void virtio_test_write(volatile uint32_t *registers, uint32_t offset, uint32_t value) {
    assert(registers == &registers_stand_in);
    switch (offset) {
    case REG_STATUS:
        if (value == 0) {
            device.resets++;
            if (device.reset_hangs) break;
            device.status = device.queue_ready = device.interrupt = 0;
            device.seen = 0;
            device.held_count = 0;
        } else {
            /* Each step adds bits to the ones before, in the specification's order. */
            assert((value & device.status) == device.status && device.resets);
            if ((value & STATUS_FEATURES_OK) && !(device.status & STATUS_FEATURES_OK)) {
                assert(value & STATUS_DRIVER);
                /* A device refuses features it did not offer, and a driver that is not a
                 * VIRTIO 1 driver. */
                bool acceptable = !(device.accepted[0] & ~device.features[0]) &&
                                  (device.accepted[1] & VIRTIO_F_VERSION_1) &&
                                  device.behavior != REFUSES_FEATURES;
                if (!acceptable) value &= ~(uint32_t)STATUS_FEATURES_OK;
            }
            if (value & STATUS_DRIVER_OK) assert((device.status & STATUS_FEATURES_OK) && device.queue_ready);
            device.status = value;
        }
        break;
    case REG_DEVICE_FEATURES_SEL: device.features_sel = value; break;
    case REG_DRIVER_FEATURES_SEL: device.driver_sel = value; break;
    case REG_DRIVER_FEATURES:
        assert(!(device.status & STATUS_FEATURES_OK));
        device.accepted[device.driver_sel] = value;
        break;
    case REG_QUEUE_SEL: assert(value == 0); break;
    case REG_QUEUE_NUM:
        /* No more than the device takes, and a power of two. */
        assert(value && value <= device.queue_max && !(value & (value - 1)));
        device.queue_num = value;
        break;
    case REG_QUEUE_DESC: device.desc = value; break;
    case REG_QUEUE_DESC + 4: device.desc |= (uint64_t)value << 32; break;
    case REG_QUEUE_DRIVER: device.avail = value; break;
    case REG_QUEUE_DRIVER + 4: device.avail |= (uint64_t)value << 32; break;
    case REG_QUEUE_DEVICE: device.used = value; break;
    case REG_QUEUE_DEVICE + 4: device.used |= (uint64_t)value << 32; break;
    case REG_QUEUE_READY:
        assert(value == 1 && (device.status & STATUS_FEATURES_OK) && device.queue_num &&
               device.desc % 16 == 0 && device.avail % 2 == 0 && device.used % 4 == 0);
        device.queue_ready = 1;
        break;
    case REG_QUEUE_NOTIFY: assert(value == 0); device_takes_queue(); break;
    case REG_INTERRUPT_ACK:
        assert(!(value & ~(uint32_t)(INTERRUPT_USED | INTERRUPT_CONFIG)));
        device.interrupt &= ~value;
        break;
    default: fprintf(stderr, "write of register %#x\n", offset); abort();
    }
}

/* A fresh device of the given kind, and what probing it gives. */
static enum virtio_blk_probe probe_queue(struct virtio_blk *dev, uint32_t version, uint32_t device_id,
                                         uint32_t features, uint32_t queue_max) {
    memset(&device, 0, sizeof(device));
    device.version = version;
    device.device_id = device_id;
    device.features[0] = features;
    device.features[1] = VIRTIO_F_VERSION_1;
    device.queue_max = queue_max;
    device.capacity = DISK_SECTORS;
    return virtio_blk_probe(dev, &registers_stand_in);
}

static enum virtio_blk_probe probe(struct virtio_blk *dev, uint32_t version, uint32_t device_id,
                                   uint32_t features) {
    return probe_queue(dev, version, device_id, features, 256);
}

static int io(struct virtio_blk *dev, uint64_t lba, uint32_t count, void *buffer, bool write) {
    return dev->ops.sync_io(dev, lba, count, (uint64_t)(uintptr_t)buffer, write);
}

static void fill_disk(void) {
    for (size_t i = 0; i < sizeof(disk); i++) disk[i] = (uint8_t)(i / SECTOR_SIZE + i);
}

static void test_probe(void) {
    struct virtio_blk dev;
    /* An empty slot, a network card: not a disk, and left untouched. */
    assert(probe(&dev, 2, 0, 0) == VIRTIO_BLK_ABSENT && device.resets == 0);
    assert(probe(&dev, 2, 1, 0) == VIRTIO_BLK_ABSENT && device.resets == 0);
    /* A disk behind the legacy transport: there, and not usable. */
    assert(probe(&dev, 1, VIRTIO_DEVICE_BLOCK, 0) == VIRTIO_BLK_UNUSABLE && device.resets == 0);

    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, BLK_F_FLUSH | 1U << 6 | 1U << 12) == VIRTIO_BLK_READY);
    assert(device.resets == 1 && allocated == QUEUE_FRAMES);
    assert(device.status == (STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK));
    /* Of what was offered only the flush is taken, and the driver says it is a VIRTIO 1 one. */
    assert(device.accepted[0] == BLK_F_FLUSH && device.accepted[1] == VIRTIO_F_VERSION_1);
    assert(device.queue_num == QUEUE_SIZE && dev.ops.total_sectors == DISK_SECTORS && dev.flush);
    assert(dev.slot_count == MAX_SLOTS && dev.free_count == QUEUE_SIZE - 2 * MAX_SLOTS);
    assert(strcmp(dev.ops.name, "virtio-blk") == 0 && !dev.irq_active);
    release(&dev);

    /* A device with a smaller queue is driven with fewer requests at once: the largest
     * power of two it takes, down to the one that still carries the largest request. */
    assert(probe_queue(&dev, 2, VIRTIO_DEVICE_BLOCK, 0, 100) == VIRTIO_BLK_READY);
    assert(device.queue_num == 64 && dev.slot_count == 8 && dev.free_count == 48);
    release(&dev);
    assert(probe_queue(&dev, 2, VIRTIO_DEVICE_BLOCK, 0, 16) == VIRTIO_BLK_READY);
    assert(device.queue_num == 16 && dev.slot_count == 2 && dev.free_count == 12);
    release(&dev);
    assert(probe_queue(&dev, 2, VIRTIO_DEVICE_BLOCK, 0, 1024) == VIRTIO_BLK_READY);
    assert(device.queue_num == QUEUE_SIZE);
    release(&dev);

    /* Each way the handshake can fail leaves no frame behind and tells the device. */
    struct virtio_blk untouched = {.last_used = 77};
    memset(&device, 0, sizeof(device));
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 256,
                                    .capacity = DISK_SECTORS};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);  /* not VIRTIO 1 */
    assert((device.status & STATUS_FAILED) && allocated == 0);
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 256,
                              .capacity = DISK_SECTORS, .features = {0, VIRTIO_F_VERSION_1}, .behavior = REFUSES_FEATURES};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);
    assert((device.status & STATUS_FAILED) && allocated == 0);
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 15,
                              .capacity = DISK_SECTORS, .features = {0, VIRTIO_F_VERSION_1}};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);  /* queue too small */
    assert((device.status & STATUS_FAILED) && allocated == 0);
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 256,
                              .capacity = DISK_SECTORS, .features = {0, VIRTIO_F_VERSION_1}, .behavior = NEEDS_RESET};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);
    assert(device.resets == 2 && allocated == 0);
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 256,
                                    .features = {0, VIRTIO_F_VERSION_1}};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);  /* no sectors */
    assert(device.resets == 2 && allocated == 0);
    /* A device that does not come out of its reset is not set up at all. */
    device = (struct virtio_device){.version = 2, .device_id = VIRTIO_DEVICE_BLOCK, .queue_max = 256,
                              .capacity = DISK_SECTORS, .features = {0, VIRTIO_F_VERSION_1},
                              .status = STATUS_DRIVER_OK, .reset_hangs = true};
    assert(virtio_blk_probe(&untouched, &registers_stand_in) == VIRTIO_BLK_UNUSABLE);
    assert(device.resets == 1 && device.status == STATUS_DRIVER_OK && allocated == 0);
    assert(untouched.last_used == 77); /* a failed probe leaves the caller's structure alone */
}

/* Which writes a disk takes, on every machine and by every driver (block.h): those that lie
 * whole in one of the filesystem's two areas. Said here sector by sector. */
static void test_where_writes_may_go(void) {
    static bool open[EXOFS_DATA_END_LBA + 64];
    for (uint32_t lba = 137; lba < 393; lba++) open[lba] = true;
    for (uint32_t lba = 2048; lba < 2048 + 32768; lba++) open[lba] = true;
    for (uint32_t lba = 0; lba < EXOFS_DATA_END_LBA; lba++) {
        bool whole = true;
        for (uint32_t count = 1; count <= 40; count++) {
            whole = whole && open[lba + count - 1];
            assert(block_write_allowed(lba, count) == whole);
        }
    }
    assert(!block_write_allowed(137, 2048) && !block_write_allowed(137, UINT64_MAX) &&
           !block_write_allowed(2048, UINT64_MAX - 2047) && !block_write_allowed(UINT64_MAX, 1) &&
           !block_write_allowed((1ULL << 32) + 137, 1) && !block_write_allowed((1ULL << 32) + 2048, 1));
}

static void test_reads_and_writes(void) {
    struct virtio_blk dev;
    static _Alignas(4096) uint8_t buffer[DISK_MAX_SECTORS_PER_IO * SECTOR_SIZE];
    fill_disk();
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, BLK_F_FLUSH) == VIRTIO_BLK_READY);

    /* One sector, several, and the most one request may carry; more requests than the
     * queue has entries, so its indices wrap. */
    assert(io(&dev, 0, 1, buffer, false) == BLOCK_OK && memcmp(buffer, disk, SECTOR_SIZE) == 0);
    assert(io(&dev, EXOFS_BASE_LBA, 8, buffer, false) == BLOCK_OK &&
           memcmp(buffer, disk + EXOFS_BASE_LBA * SECTOR_SIZE, 8 * SECTOR_SIZE) == 0);
    assert(io(&dev, 3, DISK_MAX_SECTORS_PER_IO, buffer, false) == BLOCK_OK &&
           memcmp(buffer, disk + 3 * SECTOR_SIZE, sizeof(buffer)) == 0);
    for (unsigned i = 0; i < 3 * QUEUE_SIZE; i++) {
        assert(io(&dev, i % DISK_SECTORS, 1, buffer, false) == BLOCK_OK);
        assert(memcmp(buffer, disk + (i % DISK_SECTORS) * SECTOR_SIZE, SECTOR_SIZE) == 0);
    }
    assert(device.interrupt == 0 && device.flushes == 0);
    assert(!dev.busy_mask && dev.free_count == QUEUE_SIZE - 2 * MAX_SLOTS);

    /* A write reaches the disk and is followed by a flush. */
    memset(buffer, 0x5A, 2 * SECTOR_SIZE);
    unsigned before = device.requests;
    assert(io(&dev, EXOFS_BASE_LBA + 4, 2, buffer, true) == BLOCK_OK);
    assert(device.requests == before + 2 && device.flushes == 1);
    for (unsigned i = 0; i < 2 * SECTOR_SIZE; i++)
        assert(disk[(EXOFS_BASE_LBA + 4) * SECTOR_SIZE + i] == 0x5A);

    /* Refused before the device hears of them: nothing, too much, off the end of the
     * disk, no buffer, and any write outside the filesystem. */
    before = device.requests;
    assert(io(&dev, 0, 0, buffer, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, 0, DISK_MAX_SECTORS_PER_IO + 1, buffer, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, DISK_SECTORS, 1, buffer, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, DISK_SECTORS - 1, 2, buffer, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, UINT64_MAX, 1, buffer, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, 0, 1, 0, false) == BLOCK_ERR_INVALID);
    assert(io(&dev, EXOFS_BASE_LBA - 1, 1, buffer, true) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_END_LBA - 1, 2, buffer, true) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_END_LBA, 1, buffer, true) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_DATA_LBA - 1, 1, buffer, true) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_DATA_LBA - 1, 2, buffer, true) == BLOCK_ERR_IO);
    assert(device.requests == before);
    assert(io(&dev, EXOFS_DATA_LBA, 8, buffer, true) == BLOCK_OK && device.requests > before);
    release(&dev);

    /* A disk without a cache gets no flush; a read-only one refuses the write. */
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, 0) == VIRTIO_BLK_READY && !dev.flush);
    assert(io(&dev, EXOFS_BASE_LBA, 1, buffer, true) == BLOCK_OK && device.flushes == 0);
    release(&dev);
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, BLK_F_RO) == VIRTIO_BLK_READY);
    assert(device.accepted[0] == BLK_F_RO);
    assert(io(&dev, EXOFS_BASE_LBA, 1, buffer, true) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_BASE_LBA, 1, buffer, false) == BLOCK_OK);
    release(&dev);
}

static void test_device_faults(void) {
    struct virtio_blk dev;
    static _Alignas(4096) uint8_t buffer[8 * SECTOR_SIZE];

    /* The device reports an error, or returns fewer bytes than asked for: the request
     * fails and the next one is served. A failed write is not followed by a flush. */
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, BLK_F_FLUSH) == VIRTIO_BLK_READY);
    device.behavior = IO_ERROR;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO);
    assert(io(&dev, EXOFS_BASE_LBA, 1, buffer, true) == BLOCK_ERR_IO && device.flushes == 0);
    device.behavior = SHORT_READ;
    assert(io(&dev, 5, 2, buffer, false) == BLOCK_ERR_IO);
    /* Or hands the chain back with the status byte unwritten, after one that succeeded. */
    device.behavior = ANSWERS;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_OK);
    device.behavior = NO_STATUS;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO);
    device.behavior = ANSWERS;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_OK && !dev.failed);

    /* The device never answers: the wait ends by the clock, the device is reset so that
     * it lets go of the buffer, and it is not used again. */
    device.behavior = SILENT;
    unsigned before = device.requests;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO && dev.failed && dev.stopped);
    assert(device.requests == before + 1 && device.resets == 2 && device.status == 0);
    device.behavior = ANSWERS;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO && device.requests == before + 1);
    /* Nor can it be switched to interrupts. */
    machine_listens = true;
    assert(!dev.ops.enable_irq(&dev) && !dev.irq_active);
    release(&dev);

    /* The device returns a chain the driver never gave it. */
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, 0) == VIRTIO_BLK_READY);
    device.behavior = WRONG_HEAD;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO && dev.failed);
    release(&dev);

    /* A device that does not answer and does not reset either: failed, and not stopped. */
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, 0) == VIRTIO_BLK_READY);
    device.behavior = SILENT;
    device.reset_hangs = true;
    assert(io(&dev, 5, 1, buffer, false) == BLOCK_ERR_IO && dev.failed && !dev.stopped);
    release(&dev);
}

/* Interrupt-driven requests: what each was told, in what order. */
struct result {
    unsigned data_done, completed, order;
    int status;
    bool keeps_buffer; /* its data_done() fails: the buffer could not be released */
};
enum { PAGES = BLOCK_IRQ_MAX_SEGMENTS + 1, REQUESTS = BLOCK_IRQ_QUEUE_SLOTS + MAX_SLOTS + 2 };
/* Static, so that the addresses are below the end of the RAM the driver accepts. */
static _Alignas(4096) uint8_t pages[PAGES][4096];
static struct block_irq_req requests[REQUESTS];
static struct result results[REQUESTS];
static unsigned sequence;

static bool data_done(void *opaque) {
    struct result *result = opaque;
    result->data_done++;
    return !result->keeps_buffer;
}

static void complete(void *opaque, int status) {
    struct result *result = opaque;
    result->completed++;
    result->order = ++sequence;
    result->status = status;
}

/* Request number `n`: one sector at `lba`, in a page of its own among the few there are. */
static struct block_irq_req *request_n(unsigned n, bool write, uint64_t lba) {
    results[n] = (struct result){0};
    requests[n] = (struct block_irq_req){
        .lba = lba, .sector_count = 1, .is_write = write, .segment_count = 1,
        .segments = {{(uintptr_t)pages[n % PAGES], SECTOR_SIZE}},
        .data_done = data_done, .complete = complete, .context = &results[n],
    };
    return &requests[n];
}

static int submit(struct virtio_blk *dev, unsigned n, bool write, uint64_t lba) {
    return dev->ops.submit_irq(dev, request_n(n, write, lba));
}

/* Make `req` carry `sectors` sectors in the memory from `start`, a piece for each page
 * that touches. */
static void spread(struct block_irq_req *req, uint8_t *start, uint32_t sectors) {
    uint32_t left = sectors * SECTOR_SIZE;
    req->sector_count = sectors;
    req->segment_count = 0;
    while (left) {
        uint32_t room = 4096 - (uint32_t)((uintptr_t)start & 4095);
        uint32_t length = left < room ? left : room;
        assert(req->segment_count < BLOCK_IRQ_MAX_SEGMENTS);
        req->segments[req->segment_count++] = (struct block_irq_segment){(uintptr_t)start, length};
        start += length;
        left -= length;
    }
}

/* A disk switched to interrupts, whose device holds what it is given until told. */
static void irq_disk(struct virtio_blk *dev, uint32_t features, uint32_t queue_max) {
    assert(probe_queue(dev, 2, VIRTIO_DEVICE_BLOCK, features, queue_max) == VIRTIO_BLK_READY);
    machine_listens = true;
    assert(dev->ops.enable_irq(dev) && dev->irq_active);
    device.holds = true;
    sequence = 0;
}

/* The device returns everything, oldest first, until the driver has nothing left. */
static void drain(struct virtio_blk *dev) {
    while (dev->ops.irq_busy(dev)) {
        assert(device.held_count);
        while (device.held_count) device_returns(0);
        virtio_blk_interrupt(dev);
    }
}

static void test_enable(void) {
    struct virtio_blk dev;
    assert(probe(&dev, 2, VIRTIO_DEVICE_BLOCK, 0) == VIRTIO_BLK_READY);
    /* A machine that cannot let the interrupt through: the disk stays polled. */
    machine_listens = false;
    assert(!dev.ops.enable_irq(&dev) && !dev.irq_active && strcmp(dev.ops.name, "virtio-blk") == 0);
    assert(submit(&dev, 0, false, 5) == BLOCK_ERR_UNSUPPORTED);
    assert(io(&dev, 5, 1, pages[0], false) == BLOCK_OK);

    machine_listens = true;
    listening = 0;
    assert(dev.ops.enable_irq(&dev) && listening == 1 && strcmp(dev.ops.name, "virtio-blk-irq") == 0);
    assert(!dev.ops.enable_irq(&dev) && listening == 1); /* once */
    /* From then on nothing is polled. */
    unsigned before = device.requests;
    assert(io(&dev, 5, 1, pages[0], false) == BLOCK_ERR_UNSUPPORTED && device.requests == before);
    release(&dev);
}

static void test_irq_reads(void) {
    struct virtio_blk dev;
    fill_disk();
    irq_disk(&dev, BLK_F_FLUSH, 256);
    device.holds = false;

    /* The device has answered before the submit returns, and still nothing completes
     * there: the caller is inside its syscall. The interrupt completes it. */
    assert(submit(&dev, 0, false, 7) == BLOCK_OK);
    assert(device.interrupt && !results[0].completed && dev.ops.irq_busy(&dev));
    virtio_blk_interrupt(&dev);
    assert(results[0].completed == 1 && results[0].status == BLOCK_OK && !results[0].data_done);
    assert(memcmp(pages[0], disk + 7 * SECTOR_SIZE, SECTOR_SIZE) == 0);
    assert(!device.interrupt && !dev.ops.irq_busy(&dev) && dev.irq_reported);
    /* An interrupt with nothing returned changes nothing. */
    virtio_blk_interrupt(&dev);
    assert(results[0].completed == 1 && !dev.failed);
    /* Nor does a tick with nothing in flight, however many. */
    for (unsigned i = 0; i < 2 * VIRTIO_BLK_TIMEOUT_TICKS; i++) dev.ops.irq_tick(&dev);
    assert(!dev.failed);

    /* The most one request carries, from an odd address: nine pieces, the first and the
     * last not a whole number of sectors. The device takes them as they are. */
    struct block_irq_req *big = request_n(1, false, 3);
    spread(big, pages[0] + 101, DISK_MAX_SECTORS_PER_IO);
    assert(big->segment_count == BLOCK_IRQ_MAX_SEGMENTS && big->segments[0].length % SECTOR_SIZE);
    assert(dev.ops.submit_irq(&dev, big) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    assert(results[1].completed == 1 && results[1].status == BLOCK_OK);
    assert(memcmp(pages[0] + 101, disk + 3 * SECTOR_SIZE, DISK_MAX_SECTORS_PER_IO * SECTOR_SIZE) == 0);
    assert(dev.free_count == QUEUE_SIZE - 2 * MAX_SLOTS);
    release(&dev);
}

static void test_irq_depth(void) {
    struct virtio_blk dev;
    irq_disk(&dev, 0, 256);

    /* As many reads with the device as there are slots; the rest wait. */
    for (unsigned n = 0; n < MAX_SLOTS + 2; n++) assert(submit(&dev, n, false, n) == BLOCK_OK);
    assert(dev.busy_mask == UINT32_MAX && dev.pending_count == 2 && device.held_count == MAX_SLOTS);
    /* The device returns them in any order; each freed slot takes the next that waits. */
    device_returns(31);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(results[31].order == 1 && results[0].order == 2 && results[31].status == BLOCK_OK);
    assert(!results[1].completed && !dev.pending_count && device.held_count == MAX_SLOTS);
    assert(dev.slots[0].req == &requests[MAX_SLOTS] && dev.slots[31].req == &requests[MAX_SLOTS + 1]);
    drain(&dev);
    for (unsigned n = 0; n < MAX_SLOTS + 2; n++)
        assert(results[n].completed == 1 && results[n].status == BLOCK_OK);
    assert(!dev.busy_mask && dev.free_count == QUEUE_SIZE - 2 * MAX_SLOTS && !dev.failed);

    /* Reads in nine pieces use up the data descriptors before the slots: the one that
     * finds too few waits, and starts when a chain comes back. */
    unsigned fit = (QUEUE_SIZE - 2 * MAX_SLOTS) / BLOCK_IRQ_MAX_SEGMENTS;
    for (unsigned n = 0; n <= fit; n++) {
        spread(request_n(n, false, 0), pages[0] + 101, DISK_MAX_SECTORS_PER_IO);
        assert(dev.ops.submit_irq(&dev, &requests[n]) == BLOCK_OK);
    }
    assert(fit < MAX_SLOTS && device.held_count == fit && dev.pending_count == 1);
    device_returns(5);
    virtio_blk_interrupt(&dev);
    assert(results[5].completed == 1 && device.held_count == fit && !dev.pending_count);
    drain(&dev);
    assert(results[fit].completed == 1 && dev.free_count == QUEUE_SIZE - 2 * MAX_SLOTS);
    release(&dev);

    /* The smallest queue: two requests at once, and still the largest request. */
    fill_disk();
    irq_disk(&dev, 0, 16);
    for (unsigned n = 0; n < 3; n++) assert(submit(&dev, n, false, n) == BLOCK_OK);
    assert(device.held_count == 2 && dev.pending_count == 1);
    drain(&dev);
    /* More requests than that queue has entries, so its indices wrap. */
    for (unsigned n = 0; n < 40; n++) {
        assert(submit(&dev, n, false, n) == BLOCK_OK);
        drain(&dev);
        assert(results[n].completed == 1 && results[n].status == BLOCK_OK &&
               memcmp(pages[n % PAGES], disk + n * SECTOR_SIZE, SECTOR_SIZE) == 0);
    }
    spread(request_n(3, false, 9), pages[0] + 101, DISK_MAX_SECTORS_PER_IO);
    assert(dev.ops.submit_irq(&dev, &requests[3]) == BLOCK_OK);
    drain(&dev);
    assert(results[3].status == BLOCK_OK && results[3].completed == 1 &&
           memcmp(pages[0] + 101, disk + 9 * SECTOR_SIZE, DISK_MAX_SECTORS_PER_IO * SECTOR_SIZE) == 0);
    release(&dev);
}

static void test_irq_writes(void) {
    struct virtio_blk dev;
    fill_disk();
    irq_disk(&dev, BLK_F_FLUSH, 256);
    const uint8_t *on_disk = disk + EXOFS_BASE_LBA * SECTOR_SIZE;

    /* A read, a write, and a read of what the write writes. The write waits for the
     * device to hold nothing, and the second read waits behind the write. */
    assert(submit(&dev, 0, false, EXOFS_BASE_LBA) == BLOCK_OK);
    memset(pages[1], 0x77, SECTOR_SIZE);
    assert(submit(&dev, 1, true, EXOFS_BASE_LBA) == BLOCK_OK);
    assert(submit(&dev, 2, false, EXOFS_BASE_LBA) == BLOCK_OK);
    assert(device.held_count == 1 && dev.pending_count == 2 && !dev.writer);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(results[0].completed == 1 && pages[0][0] != 0x77);       /* the first read saw the old sector */
    assert(dev.writer == &requests[1] && device.held_count == 1 && dev.pending_count == 1);
    /* The data is written: its buffer is released, and the flush is with the device.
     * The write is not finished. */
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(on_disk[0] == 0x77 && results[1].data_done == 1 && !results[1].completed);
    assert(dev.flushing && device.held_count == 1 && device.flushes == 0 && dev.pending_count == 1);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(device.flushes == 1 && results[1].completed == 1 && results[1].status == BLOCK_OK);
    assert(!dev.writer && !dev.flushing && device.held_count == 1 && !dev.pending_count);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(results[2].completed == 1 && pages[2][0] == 0x77);       /* the second saw the new one */
    assert(results[0].order == 1 && results[1].order == 2 && results[2].order == 3);

    /* Two writes: one at a time. */
    assert(submit(&dev, 3, true, EXOFS_BASE_LBA + 1) == BLOCK_OK);
    assert(submit(&dev, 4, true, EXOFS_BASE_LBA + 2) == BLOCK_OK);
    assert(device.held_count == 1 && dev.pending_count == 1);
    drain(&dev);
    assert(results[3].order == 4 && results[4].order == 5 && device.flushes == 3);

    /* A write past the end of the filesystem, or before it, never reaches the device. */
    unsigned before = device.requests;
    assert(submit(&dev, 5, true, EXOFS_BASE_LBA - 1) == BLOCK_ERR_IO);
    assert(submit(&dev, 5, true, EXOFS_END_LBA) == BLOCK_ERR_IO);
    assert(submit(&dev, 5, true, EXOFS_DATA_LBA - 1) == BLOCK_ERR_IO);
    spread(request_n(5, true, EXOFS_END_LBA - 1), pages[0], 2);
    assert(dev.ops.submit_irq(&dev, &requests[5]) == BLOCK_ERR_IO);
    assert(device.requests == before && !results[5].completed);
    release(&dev);

    /* A disk without a cache: the write is finished when its data is written. */
    irq_disk(&dev, 0, 256);
    assert(submit(&dev, 0, true, EXOFS_BASE_LBA) == BLOCK_OK);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(results[0].completed == 1 && results[0].data_done == 1 && results[0].status == BLOCK_OK);
    assert(!device.held_count && !device.flushes && !dev.writer);
    release(&dev);
}

static void test_irq_refusals(void) {
    struct virtio_blk dev;
    irq_disk(&dev, 0, 256);
    unsigned before = device.requests;
    struct block_irq_req *req = request_n(0, false, 5);

    assert(dev.ops.submit_irq(&dev, 0) == BLOCK_ERR_INVALID);
#define REFUSED(change) do { request_n(0, false, 5); change; \
        assert(dev.ops.submit_irq(&dev, req) == BLOCK_ERR_INVALID); } while (0)
    REFUSED(req->complete = 0);
    REFUSED(req->sector_count = 0);
    /* One sector more than a request may carry, in pieces that are each in order and
     * add up: only the limit refuses it. */
    REFUSED(spread(req, pages[0], DISK_MAX_SECTORS_PER_IO + 1));
    REFUSED(req->segment_count = 0);
    /* More pieces than a request has room for, the nine there are in order and adding
     * up: the tenth would be read from beyond the array, which the sanitizer run shows. */
    REFUSED(spread(req, pages[0] + 101, DISK_MAX_SECTORS_PER_IO);
            req->segment_count = BLOCK_IRQ_MAX_SEGMENTS + 1);
    REFUSED(req->lba = DISK_SECTORS);
    REFUSED(req->lba = UINT64_MAX);
    REFUSED(spread(req, pages[0], 2); req->lba = DISK_SECTORS - 1);
    REFUSED(req->segments[0].phys_addr = 0);
    REFUSED(req->segments[0].length = 0);
    REFUSED(req->segments[0].phys_addr = PMM_MAX_PHYS);                  /* not RAM */
    REFUSED(req->segments[0].phys_addr = (uintptr_t)pages[0] + 4000);    /* crosses a page */
    REFUSED(req->segments[0].length = SECTOR_SIZE - 1);                  /* less than the request */
    REFUSED(req->segments[0].length = SECTOR_SIZE + 1);                  /* more than the request */
    REFUSED(req->segment_count = 2; req->segments[1] = req->segments[0]); /* more, in a second piece */
    /* An empty piece after pieces that add up: a descriptor of no bytes, which a device
     * may take for a broken queue (QEMU does). */
    REFUSED(req->segment_count = 2; req->segments[1].phys_addr = (uintptr_t)pages[1];
            req->segments[1].length = 0);
#undef REFUSED
    assert(device.requests == before && !results[0].completed && !dev.ops.irq_busy(&dev));
    release(&dev);
}

static void test_irq_queue_full(void) {
    struct virtio_blk dev;
    irq_disk(&dev, BLK_F_FLUSH, 256);
    /* A write has the device; everything after it waits, up to what the queue must hold. */
    assert(submit(&dev, 0, true, EXOFS_BASE_LBA) == BLOCK_OK);
    for (unsigned n = 1; n <= BLOCK_IRQ_QUEUE_SLOTS; n++) assert(submit(&dev, n, false, n) == BLOCK_OK);
    assert(dev.pending_count == BLOCK_IRQ_QUEUE_SLOTS && device.held_count == 1);
    assert(submit(&dev, BLOCK_IRQ_QUEUE_SLOTS + 1, false, 1) == BLOCK_ERR_AGAIN);
    assert(!results[BLOCK_IRQ_QUEUE_SLOTS + 1].completed);
    /* They are started in the order they were submitted. */
    drain(&dev);
    for (unsigned n = 0; n <= BLOCK_IRQ_QUEUE_SLOTS; n++)
        assert(results[n].completed == 1 && results[n].status == BLOCK_OK && results[n].order == n + 1);
    assert(submit(&dev, 0, false, 1) == BLOCK_OK);
    drain(&dev);
    release(&dev);
}

static void test_irq_request_errors(void) {
    struct virtio_blk dev;
    irq_disk(&dev, BLK_F_FLUSH, 256);
    device.holds = false;

    /* The device reports an error or a short read: that request fails, the disk goes on.
     * A write whose data failed is not flushed, and its buffer is released by its end. */
    device.behavior = IO_ERROR;
    assert(submit(&dev, 0, false, 5) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    assert(results[0].completed == 1 && results[0].status == BLOCK_ERR_IO);
    assert(submit(&dev, 1, true, EXOFS_BASE_LBA) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    assert(results[1].completed == 1 && results[1].status == BLOCK_ERR_IO && !results[1].data_done);
    assert(!device.flushes && !dev.writer);
    device.behavior = SHORT_READ;
    spread(request_n(2, false, 5), pages[0], 2);
    assert(dev.ops.submit_irq(&dev, &requests[2]) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    assert(results[2].completed == 1 && results[2].status == BLOCK_ERR_IO);
    /* The status byte left unwritten, in a slot whose last request succeeded. */
    device.behavior = ANSWERS;
    assert(submit(&dev, 5, false, 5) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    device.behavior = NO_STATUS;
    assert(submit(&dev, 6, false, 5) == BLOCK_OK);
    virtio_blk_interrupt(&dev);
    assert(results[5].status == BLOCK_OK && results[6].completed == 1 && results[6].status == BLOCK_ERR_IO);

    /* The flush fails: so does the write. */
    device.behavior = ANSWERS;
    device.holds = true;
    assert(submit(&dev, 3, true, EXOFS_BASE_LBA) == BLOCK_OK);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    device.behavior = IO_ERROR;
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(results[3].completed == 1 && results[3].status == BLOCK_ERR_IO && results[3].data_done == 1);
    device.behavior = ANSWERS;
    assert(submit(&dev, 4, false, 5) == BLOCK_OK);
    drain(&dev);
    assert(results[4].status == BLOCK_OK && !dev.failed && device.resets == 1);
    release(&dev);
}

/* Three reads with the device and a write waiting. */
static void busy_disk(struct virtio_blk *dev) {
    irq_disk(dev, BLK_F_FLUSH, 256);
    for (unsigned n = 0; n < 3; n++) assert(submit(dev, n, false, n) == BLOCK_OK);
    assert(submit(dev, 3, true, EXOFS_BASE_LBA) == BLOCK_OK);
    assert(device.held_count == 3 && dev->pending_count == 1);
}

/* The disk failed and its device stopped: every request has failed, once, and no more
 * are taken. */
static void assert_failed_and_stopped(struct virtio_blk *dev) {
    assert(dev->failed && dev->stopped && device.resets == 2 && device.status == 0);
    for (unsigned n = 0; n < 4; n++)
        assert(results[n].completed == 1 && results[n].status == BLOCK_ERR_IO);
    assert(!dev->busy_mask && !dev->pending_count && !dev->ops.irq_busy(dev));
    unsigned before = device.requests;
    assert(submit(dev, 4, false, 1) == BLOCK_ERR_IO && device.requests == before);
    virtio_blk_interrupt(dev);
    dev->ops.irq_tick(dev);
    assert(results[0].completed == 1 && !results[4].completed);
}

static void test_irq_device_failures(void) {
    struct virtio_blk dev;

    /* A chain the driver never gave it. */
    busy_disk(&dev);
    device.behavior = WRONG_HEAD;
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert_failed_and_stopped(&dev);
    release(&dev);

    /* A chain of a slot that holds no request. */
    busy_disk(&dev);
    device.behavior = IDLE_HEAD;
    device_returns(2);
    virtio_blk_interrupt(&dev);
    assert_failed_and_stopped(&dev);
    release(&dev);

    /* The device says it cannot go on. */
    busy_disk(&dev);
    device.behavior = NEEDS_RESET;
    device.interrupt |= INTERRUPT_CONFIG;
    virtio_blk_interrupt(&dev);
    assert_failed_and_stopped(&dev);
    release(&dev);

    /* A request the device never returns: after VIRTIO_BLK_TIMEOUT_TICKS ticks, no sooner. */
    busy_disk(&dev);
    for (unsigned i = 1; i < VIRTIO_BLK_TIMEOUT_TICKS; i++) dev.ops.irq_tick(&dev);
    assert(!dev.failed && !results[0].completed);
    dev.ops.irq_tick(&dev);
    assert_failed_and_stopped(&dev);
    release(&dev);

    /* Each chain has its own time: a write's flush starts counting when it is handed over. */
    irq_disk(&dev, BLK_F_FLUSH, 256);
    assert(submit(&dev, 0, true, EXOFS_BASE_LBA) == BLOCK_OK);
    for (unsigned i = 1; i < VIRTIO_BLK_TIMEOUT_TICKS; i++) dev.ops.irq_tick(&dev);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    for (unsigned i = 1; i < VIRTIO_BLK_TIMEOUT_TICKS; i++) dev.ops.irq_tick(&dev);
    assert(!dev.failed && dev.flushing && !results[0].completed);
    dev.ops.irq_tick(&dev);
    assert(dev.failed && results[0].completed == 1 && results[0].status == BLOCK_ERR_IO);
    release(&dev);

    /* A write whose buffer cannot be released. */
    irq_disk(&dev, BLK_F_FLUSH, 256);
    request_n(0, true, EXOFS_BASE_LBA);
    results[0].keeps_buffer = true;
    assert(dev.ops.submit_irq(&dev, &requests[0]) == BLOCK_OK);
    device_returns(0);
    virtio_blk_interrupt(&dev);
    assert(dev.failed && results[0].data_done == 1 && results[0].completed == 1 &&
           results[0].status == BLOCK_ERR_IO && !device.flushes);
    release(&dev);

    /* A device that fails and does not reset may still write into the buffers of the
     * requests it holds: those are not completed, so their buffers stay pinned, until a
     * tick finds the device stopped. What was waiting never reached it and fails at once. */
    busy_disk(&dev);
    device.reset_hangs = true;
    for (unsigned i = 0; i < VIRTIO_BLK_TIMEOUT_TICKS; i++) dev.ops.irq_tick(&dev);
    assert(dev.failed && !dev.stopped && device.resets == 2);
    assert(!results[0].completed && !results[1].completed && !results[2].completed);
    assert(results[3].completed == 1 && results[3].status == BLOCK_ERR_IO);
    assert(dev.ops.irq_busy(&dev) && submit(&dev, 4, false, 1) == BLOCK_ERR_IO);
    dev.ops.irq_tick(&dev);
    virtio_blk_interrupt(&dev);
    assert(!results[0].completed && !dev.stopped);
    device.status = 0; /* the reset took after all */
    dev.ops.irq_tick(&dev);
    assert(dev.stopped && !dev.ops.irq_busy(&dev));
    for (unsigned n = 0; n < 4; n++)
        assert(results[n].completed == 1 && results[n].status == BLOCK_ERR_IO);
    release(&dev);
}

int main(void) {
    test_probe();
    test_where_writes_may_go();
    test_reads_and_writes();
    test_device_faults();
    test_enable();
    test_irq_reads();
    test_irq_depth();
    test_irq_writes();
    test_irq_refusals();
    test_irq_queue_full();
    test_irq_request_errors();
    test_irq_device_failures();
    assert(allocated == 0);
    puts("virtio block driver tests passed");
    return 0;
}
