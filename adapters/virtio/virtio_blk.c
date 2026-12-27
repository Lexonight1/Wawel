#include "virtio_blk.h"
#include "virtio_mmio.h"
#include "clock.h"
#include "console.h"
#include "exo_config.h"
#include "memory_map.h"
#include "mm/pmm.h"

/* The block device's own registers and feature bits (VIRTIO 1.2, 5.2). */
#define REG_CONFIG_CAPACITY REG_CONFIG /* 64 bits, in 512-byte sectors */
#define BLK_F_RO          (1U << 5)   /* word 0: the disk is read-only */
#define BLK_F_FLUSH       (1U << 9)   /* word 0: it has a cache and takes a flush request */

enum { BLK_T_IN = 0, BLK_T_OUT = 1, BLK_T_FLUSH = 4 };
enum { BLK_S_OK = 0, BLK_S_PENDING = 0xFF /* ours: never written by a device that answered */ };

#define QUEUE_SIZE     VIRTIO_BLK_QUEUE_SIZE
#define MAX_SLOTS      VIRTIO_BLK_MAX_SLOTS
#define MIN_QUEUE_SIZE 16U
#define QUEUE_FRAMES   2U
/* Of every eight descriptors one starts a slot's chain, one ends it and six carry data. */
#define SLOTS_IN(queue_size) ((queue_size) / 8U)
_Static_assert(SLOTS_IN(QUEUE_SIZE) == MAX_SLOTS, "the largest queue fills every slot");
_Static_assert(MIN_QUEUE_SIZE - 2 * SLOTS_IN(MIN_QUEUE_SIZE) >= BLOCK_IRQ_MAX_SEGMENTS,
               "the smallest queue carries the largest request");

#ifndef VIRTIO_BLK_TIMEOUT_US
#define VIRTIO_BLK_TIMEOUT_US 30000000ULL /* what every other polled disk wait is given */
#endif
#ifndef VIRTIO_BLK_RESET_TIMEOUT_US
#define VIRTIO_BLK_RESET_TIMEOUT_US 1000000ULL /* what the PC's AHCI engine gets to stop */
#endif
/* The same 30 s for a request waited for by interrupt, counted by the tick as the PC's
 * AHCI_TIMEOUT_TICKS is. */
#define VIRTIO_BLK_TIMEOUT_TICKS 3000U

/* The split virtqueue (2.7) and, after it, what each slot's chain points at. A request is
 * a chain: its header, its data in up to BLOCK_IRQ_MAX_SEGMENTS pieces (none for a
 * flush), and the status byte the device writes last. Slot s owns descriptor s, which
 * describes its header, and descriptor slot_count + s, which describes its status byte;
 * both are written once. The descriptors after those carry data and are taken from a
 * stack as chains are built. So the head of a chain is its slot's number, and that is
 * what the device hands back. The arrays have room for the largest queue; a device with a
 * smaller one uses the front of each. */
struct virtio_blk_header { uint32_t type, reserved; uint64_t sector; };
struct virtio_blk_queue {
    struct virtq_desc desc[QUEUE_SIZE];
    struct { uint16_t flags, idx, ring[QUEUE_SIZE]; } avail;
    _Alignas(4) struct { uint16_t flags, idx; struct virtq_used_elem ring[QUEUE_SIZE]; } used;
    struct virtio_blk_header header[MAX_SLOTS];
    uint8_t status[MAX_SLOTS];
};
_Static_assert(sizeof(struct virtio_blk_queue) <= QUEUE_FRAMES * ARCH_PAGE_SIZE,
               "the queue fits its frames");

/* Reset the device. Once its status reads 0 it no longer touches the queue or any buffer
 * it was given (2.4.1, 2.4.2). False if that does not happen within the time allowed. */
static bool reset_device(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, 0);
    uint64_t deadline = exo_clock_deadline_us(VIRTIO_BLK_RESET_TIMEOUT_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (!reg_read(registers, REG_STATUS)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

static void acknowledge_interrupt(struct virtio_blk *dev) {
    virtio_acknowledge_interrupt(dev->registers);
}

static uint32_t free_slots(const struct virtio_blk *dev) {
    return ~dev->busy_mask & (UINT32_MAX >> (32U - dev->slot_count));
}

/* Hand the device slot `slot`'s chain: `type` on the sectors from `lba`, the data in
 * `count` pieces. The caller has checked that the slot and that many data descriptors
 * are free. */
static void issue(struct virtio_blk *dev, uint32_t slot, uint32_t type, uint64_t lba,
                  const struct block_irq_segment *segments, uint32_t count) {
    struct virtio_blk_queue *queue = dev->queue;
    struct virtio_blk_slot *state = &dev->slots[slot];
    uint16_t link = (uint16_t)slot; /* the descriptor whose `next` is written next */
    uint32_t bytes = 0;

    queue->header[slot] = (struct virtio_blk_header){type, 0, lba};
    queue->status[slot] = BLK_S_PENDING;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t index = dev->free_data[--dev->free_count];
        state->data[i] = index;
        queue->desc[index] = (struct virtq_desc){
            segments[i].phys_addr, segments[i].length,
            (uint16_t)(DESC_NEXT | (type == BLK_T_IN ? DESC_WRITE : 0)), 0};
        queue->desc[link].next = index;
        link = index;
        bytes += segments[i].length;
    }
    queue->desc[link].next = (uint16_t)(dev->slot_count + slot);
    state->data_count = (uint16_t)count;
    state->ticks = 0;
    /* A read is whole only if the device wrote every byte asked for, and the status. */
    state->expected = (type == BLK_T_IN ? bytes : 0) + 1;
    dev->busy_mask |= 1U << slot;

    queue->avail.ring[queue->avail.idx % dev->queue_size] = (uint16_t)slot;
    /* The device reads the ring entry only after it sees the index move. */
    __atomic_store_n(&queue->avail.idx, (uint16_t)(queue->avail.idx + 1), __ATOMIC_RELEASE);
    reg_write(dev->registers, REG_QUEUE_NOTIFY, 0);
}

/* The next chain the device has handed back, if there is one. */
static bool next_used(struct virtio_blk *dev, struct virtq_used_elem *done) {
    struct virtio_blk_queue *queue = dev->queue;
    if (__atomic_load_n(&queue->used.idx, __ATOMIC_ACQUIRE) == dev->last_used) return false;
    *done = queue->used.ring[dev->last_used++ % dev->queue_size];
    return true;
}

/* Slot `slot`'s chain is back, the device having written `written` bytes into it: its
 * data descriptors are free again. True if the device did all that was asked. */
static bool chain_returned(struct virtio_blk *dev, uint32_t slot, uint32_t written) {
    struct virtio_blk_slot *state = &dev->slots[slot];
    while (state->data_count) dev->free_data[dev->free_count++] = state->data[--state->data_count];
    return dev->queue->status[slot] == BLK_S_OK && written == state->expected;
}

/* The request in `slot` is over. */
static void finish(struct virtio_blk *dev, uint32_t slot, int status) {
    struct block_irq_req *req = dev->slots[slot].req;
    dev->slots[slot].req = 0;
    dev->busy_mask &= ~(1U << slot);
    if (req == dev->writer) {
        dev->writer = 0;
        dev->flushing = false;
    }
    req->complete(req->context, status);
}

static struct block_irq_req *pop_pending(struct virtio_blk *dev) {
    struct block_irq_req *req = dev->pending[dev->pending_head];
    dev->pending_head = (dev->pending_head + 1U) % BLOCK_IRQ_QUEUE_SLOTS;
    dev->pending_count--;
    return req;
}

/* The device has stopped: the requests that were with it fail. */
static void fail_outstanding(struct virtio_blk *dev) {
    for (uint32_t busy = dev->busy_mask; busy; busy &= busy - 1) {
        uint32_t slot = (uint32_t)__builtin_ctz(busy);
        if (dev->slots[slot].req) finish(dev, slot, BLOCK_ERR_IO);
    }
    dev->busy_mask = 0;
}

/* The device went wrong in a way that leaves the queue in an unknown state: it is reset
 * and never used again. A request that was with it fails only once the device has
 * stopped, because until then the device may still write into that request's buffers;
 * the requests that were waiting never reached it and fail now. */
static void device_failure(struct virtio_blk *dev) {
    dev->failed = true;
    dev->stopped = reset_device(dev->registers);
    kprint(dev->stopped ? "[VIRTIO] Disk failed and was reset.\n"
                        : "[VIRTIO] Disk failed and did not reset; its requests' buffers are retained.\n");
    if (dev->stopped) fail_outstanding(dev);
    while (dev->pending_count) {
        struct block_irq_req *req = pop_pending(dev);
        req->complete(req->context, BLOCK_ERR_IO);
    }
}

/* One polled request: `type` on `count` sectors from `lba`, the data at phys_addr. A
 * flush has no data. */
static int request(struct virtio_blk *dev, uint32_t type, uint64_t lba, uint32_t count,
                   uint64_t phys_addr) {
    struct block_irq_segment data = {phys_addr, count * SECTOR_SIZE};
    struct virtq_used_elem done;
    issue(dev, 0, type, lba, &data, count ? 1 : 0);

    uint64_t deadline = exo_clock_deadline_us(VIRTIO_BLK_TIMEOUT_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (next_used(dev, &done)) break;
        if (expired) {
            device_failure(dev);
            return BLOCK_ERR_IO;
        }
        arch_cpu_pause();
    }
    /* Nothing waits for the interrupt the device raised with the completion. */
    acknowledge_interrupt(dev);
    if (done.id != 0) { /* not the one chain there is */
        device_failure(dev);
        return BLOCK_ERR_IO;
    }
    bool ok = chain_returned(dev, 0, done.len);
    dev->busy_mask = 0;
    return ok ? BLOCK_OK : BLOCK_ERR_IO;
}

/* As on every disk of this system: nothing outside the filesystem is ever written. */
static bool write_allowed(uint64_t lba, uint32_t count) {
    return lba >= EXOFS_BASE_LBA && lba < EXOFS_END_LBA && count <= EXOFS_END_LBA - lba;
}

static int virtio_blk_sync_io(void *ctx, uint64_t lba, uint32_t count, uint64_t phys_addr,
                              bool is_write) {
    struct virtio_blk *dev = ctx;
    if (!count || count > DISK_MAX_SECTORS_PER_IO || !phys_addr ||
        lba >= dev->ops.total_sectors || count > dev->ops.total_sectors - lba)
        return BLOCK_ERR_INVALID;
    if (is_write && !write_allowed(lba, count)) return BLOCK_ERR_IO;
    if (dev->irq_active) return BLOCK_ERR_UNSUPPORTED;

    uint64_t flags = exo_spin_lock_irqsave(&dev->lock);
    int status = BLOCK_ERR_IO;
    if (!dev->failed) {
        status = request(dev, is_write ? BLK_T_OUT : BLK_T_IN, lba, count, phys_addr);
        /* A write is finished when it would survive a power loss. */
        if (status == BLOCK_OK && is_write && dev->flush) status = request(dev, BLK_T_FLUSH, 0, 0, 0);
    }
    exo_spin_unlock_irqrestore(&dev->lock, flags);
    return status;
}

/* A write waits until the device holds nothing and then has it to itself, so that what
 * was submitted before it is done before it and what was submitted after it sees its
 * data: the device itself promises no order among the requests it holds (5.2.6). A read
 * needs a free slot and a data descriptor for each of its pieces. */
static bool can_start(const struct virtio_blk *dev, const struct block_irq_req *req) {
    if (dev->writer) return false;
    if (req->is_write) return !dev->busy_mask;
    return free_slots(dev) && dev->free_count >= req->segment_count;
}

static void start_request(struct virtio_blk *dev, struct block_irq_req *req) {
    uint32_t slot = (uint32_t)__builtin_ctz(free_slots(dev));
    dev->slots[slot].req = req;
    if (req->is_write) dev->writer = req;
    issue(dev, slot, req->is_write ? BLK_T_OUT : BLK_T_IN, req->lba, req->segments,
          req->segment_count);
}

/* Start what waits, in the order it was submitted, for as long as the first can start. */
static void start_pending(struct virtio_blk *dev) {
    while (dev->pending_count && !dev->failed && can_start(dev, dev->pending[dev->pending_head]))
        start_request(dev, pop_pending(dev));
}

static bool virtio_blk_enable_irq(void *ctx) {
    struct virtio_blk *dev = ctx;
    if (dev->failed || dev->irq_active || !virtio_blk_listen(dev)) return false;
    dev->irq_active = true;
    dev->ops.name = "virtio-blk-irq";
    kprint("[VIRTIO] Interrupt-driven disk enabled.\n");
    return true;
}

static int virtio_blk_submit_irq(void *ctx, struct block_irq_req *req) {
    struct virtio_blk *dev = ctx;
    if (!req || !req->complete || !req->sector_count ||
        req->sector_count > DISK_MAX_SECTORS_PER_IO ||
        !req->segment_count || req->segment_count > BLOCK_IRQ_MAX_SEGMENTS ||
        req->lba >= dev->ops.total_sectors || req->sector_count > dev->ops.total_sectors - req->lba)
        return BLOCK_ERR_INVALID;
    if (req->is_write && !write_allowed(req->lba, req->sector_count)) return BLOCK_ERR_IO;
    /* The pieces are frames of RAM, none crossing a page, and together the whole request.
     * The device takes them at any address and of any length. */
    uint32_t total = 0;
    for (uint32_t i = 0; i < req->segment_count; i++) {
        uint64_t phys = req->segments[i].phys_addr;
        uint32_t length = req->segments[i].length;
        if (!phys || !length || phys >= PMM_MAX_PHYS || length > PMM_MAX_PHYS - phys ||
            length > PAGE_SIZE - (phys & (PAGE_SIZE - 1)) ||
            length > req->sector_count * SECTOR_SIZE - total) return BLOCK_ERR_INVALID;
        total += length;
    }
    if (total != req->sector_count * SECTOR_SIZE) return BLOCK_ERR_INVALID;

    uint64_t flags = exo_spin_lock_irqsave(&dev->lock);
    int status = BLOCK_OK;
    if (!dev->irq_active) status = BLOCK_ERR_UNSUPPORTED;
    else if (dev->failed) status = BLOCK_ERR_IO;
    /* Never completed from here: the caller is still inside its syscall. */
    else if (!dev->pending_count && can_start(dev, req)) start_request(dev, req);
    else if (dev->pending_count == BLOCK_IRQ_QUEUE_SLOTS) status = BLOCK_ERR_AGAIN;
    else {
        dev->pending[(dev->pending_head + dev->pending_count) % BLOCK_IRQ_QUEUE_SLOTS] = req;
        dev->pending_count++;
    }
    exo_spin_unlock_irqrestore(&dev->lock, flags);
    return status;
}

/* The chain of the request in `slot` is back. A write's data is followed by a flush in
 * the same slot, and the write is finished when that is back too. */
static void request_returned(struct virtio_blk *dev, uint32_t slot, uint32_t written) {
    struct block_irq_req *req = dev->slots[slot].req;
    bool ok = chain_returned(dev, slot, written);
    bool data_written = ok && req->is_write && !dev->flushing;
    if (data_written && req->data_done && !req->data_done(req->context)) {
        device_failure(dev);
    } else if (data_written && dev->flush) {
        dev->flushing = true;
        issue(dev, slot, BLK_T_FLUSH, 0, 0, 0);
    } else {
        finish(dev, slot, ok ? BLOCK_OK : BLOCK_ERR_IO);
    }
}

void virtio_blk_interrupt(struct virtio_blk *dev) {
    uint64_t flags = exo_spin_lock_irqsave(&dev->lock);
    acknowledge_interrupt(dev);
    if (dev->irq_active && !dev->failed) {
        struct virtq_used_elem done;
        /* An error the device cannot recover from: nothing it holds will complete. */
        if (reg_read(dev->registers, REG_STATUS) & STATUS_NEEDS_RESET) device_failure(dev);
        while (!dev->failed && next_used(dev, &done)) {
            /* A chain the driver never gave it, or one it has returned already. */
            if (done.id >= dev->slot_count || !dev->slots[done.id].req) {
                device_failure(dev);
                break;
            }
            if (!dev->irq_reported) {
                dev->irq_reported = true;
                kprint("[VIRTIO] IRQ completion observed.\n");
            }
            request_returned(dev, done.id, done.len);
        }
        start_pending(dev);
    }
    exo_spin_unlock_irqrestore(&dev->lock, flags);
}

static void virtio_blk_irq_tick(void *ctx) {
    struct virtio_blk *dev = ctx;
    uint64_t flags = exo_spin_lock_irqsave(&dev->lock);
    if (dev->failed) {
        /* A device that had not stopped keeps its requests' buffers until it has. */
        if (dev->busy_mask && !reg_read(dev->registers, REG_STATUS)) {
            dev->stopped = true;
            fail_outstanding(dev);
        }
    } else {
        bool timed_out = false;
        for (uint32_t busy = dev->busy_mask; busy; busy &= busy - 1)
            if (++dev->slots[__builtin_ctz(busy)].ticks >= VIRTIO_BLK_TIMEOUT_TICKS) timed_out = true;
        if (timed_out) {
            kprint("[VIRTIO] A disk request timed out.\n");
            device_failure(dev);
        }
    }
    exo_spin_unlock_irqrestore(&dev->lock, flags);
}

static bool virtio_blk_irq_busy(void *ctx) {
    struct virtio_blk *dev = ctx;
    uint64_t flags = exo_spin_lock_irqsave(&dev->lock);
    bool busy = dev->busy_mask || dev->pending_count;
    exo_spin_unlock_irqrestore(&dev->lock, flags);
    return busy;
}

/* The device's side of the handshake failed: tell it so, as the specification asks. */
static enum virtio_blk_probe give_up(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, reg_read(registers, REG_STATUS) | STATUS_FAILED);
    return VIRTIO_BLK_UNUSABLE;
}

enum virtio_blk_probe virtio_blk_probe(struct virtio_blk *dev, volatile uint32_t *registers) {
    if (reg_read(registers, REG_MAGIC) != VIRTIO_MAGIC ||
        reg_read(registers, REG_DEVICE_ID) != VIRTIO_DEVICE_BLOCK) return VIRTIO_BLK_ABSENT;
    /* A disk behind the legacy transport: a different queue layout, not driven here. */
    if (reg_read(registers, REG_VERSION) != VIRTIO_VERSION) return VIRTIO_BLK_UNUSABLE;

    /* Device initialization, in the order of VIRTIO 1.2, 3.1.1. */
    if (!reset_device(registers)) return VIRTIO_BLK_UNUSABLE;
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);

    reg_write(registers, REG_DEVICE_FEATURES_SEL, 0);
    uint32_t offered = reg_read(registers, REG_DEVICE_FEATURES);
    reg_write(registers, REG_DEVICE_FEATURES_SEL, 1);
    if (!(reg_read(registers, REG_DEVICE_FEATURES) & VIRTIO_F_VERSION_1)) return give_up(registers);
    /* Accepted: a read-only disk as it is, and its cache flush. Nothing else is used. */
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 0);
    reg_write(registers, REG_DRIVER_FEATURES, offered & (BLK_F_RO | BLK_F_FLUSH));
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 1);
    reg_write(registers, REG_DRIVER_FEATURES, VIRTIO_F_VERSION_1);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK);
    if (!(reg_read(registers, REG_STATUS) & STATUS_FEATURES_OK)) return give_up(registers);

    /* The largest queue the device takes, up to ours; a queue's size is a power of two. */
    reg_write(registers, REG_QUEUE_SEL, 0);
    uint32_t queue_max = reg_read(registers, REG_QUEUE_NUM_MAX), queue_size = QUEUE_SIZE;
    while (queue_size > queue_max) queue_size /= 2;
    if (reg_read(registers, REG_QUEUE_READY) || queue_size < MIN_QUEUE_SIZE) return give_up(registers);
    uint64_t frames = pmm_alloc_contiguous(QUEUE_FRAMES);
    if (!frames) return give_up(registers);
    struct virtio_blk_queue *queue = arch_phys_ptr(frames);
    for (size_t i = 0; i < QUEUE_FRAMES * ARCH_PAGE_SIZE; i++) ((volatile uint8_t *)queue)[i] = 0;
    reg_write(registers, REG_QUEUE_NUM, queue_size);
    reg_write64(registers, REG_QUEUE_DESC, frames + offsetof(struct virtio_blk_queue, desc));
    reg_write64(registers, REG_QUEUE_DRIVER, frames + offsetof(struct virtio_blk_queue, avail));
    reg_write64(registers, REG_QUEUE_DEVICE, frames + offsetof(struct virtio_blk_queue, used));
    reg_write(registers, REG_QUEUE_READY, 1);
    reg_write(registers, REG_STATUS,
              STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);

    uint64_t sectors = reg_read(registers, REG_CONFIG_CAPACITY) |
                       (uint64_t)reg_read(registers, REG_CONFIG_CAPACITY + 4) << 32;
    if (!sectors || (reg_read(registers, REG_STATUS) & (STATUS_NEEDS_RESET | STATUS_FAILED))) {
        /* Reset: the device lets go of the queue's frames. One that does not keeps them. */
        if (reset_device(registers))
            for (uint32_t i = 0; i < QUEUE_FRAMES; i++) pmm_free_frame(frames + i * ARCH_PAGE_SIZE);
        return VIRTIO_BLK_UNUSABLE;
    }

    /* The caller's structure is written only now that the disk is usable. */
    for (size_t i = 0; i < sizeof(*dev); i++) ((uint8_t *)dev)[i] = 0;
    dev->ops = (struct block_ops){
        .name = "virtio-blk", .total_sectors = sectors, .sync_io = virtio_blk_sync_io,
        .enable_irq = virtio_blk_enable_irq, .submit_irq = virtio_blk_submit_irq,
        .irq_tick = virtio_blk_irq_tick, .irq_busy = virtio_blk_irq_busy,
    };
    dev->registers = registers;
    dev->queue = queue;
    dev->queue_phys = frames;
    dev->queue_size = (uint16_t)queue_size;
    dev->slot_count = (uint16_t)SLOTS_IN(queue_size);
    dev->flush = offered & BLK_F_FLUSH;
    for (uint32_t slot = 0; slot < dev->slot_count; slot++) {
        queue->desc[slot] = (struct virtq_desc){
            frames + offsetof(struct virtio_blk_queue, header) + slot * sizeof(queue->header[0]),
            sizeof(queue->header[0]), DESC_NEXT, 0};
        queue->desc[dev->slot_count + slot] = (struct virtq_desc){
            frames + offsetof(struct virtio_blk_queue, status) + slot, 1, DESC_WRITE, 0};
    }
    for (uint32_t index = 2U * dev->slot_count; index < queue_size; index++)
        dev->free_data[dev->free_count++] = (uint16_t)index;
    return VIRTIO_BLK_READY;
}
