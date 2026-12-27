#ifndef _ADAPTERS_VIRTIO_VIRTIO_BLK_H_
#define _ADAPTERS_VIRTIO_VIRTIO_BLK_H_

#include <stdint.h>
#include "block.h"
#include "smp.h"

/* A virtio block device behind the memory-mapped transport: the disk of QEMU's virt
 * machines (Virtual I/O Device (VIRTIO) Version 1.2, sections 2.7, 4.2 and 5.2). It is
 * shared by the architectures whose machines have such a disk; where the devices are is
 * the architecture's to find out (a device tree's "virtio,mmio" nodes), and so is how a
 * device's interrupt reaches virtio_blk_interrupt().
 *
 * The driver starts polled: one request at a time, waited for by the kernel clock. That
 * is how the boot disk is chosen. Once the block layer enables interrupts on the chosen
 * disk it behaves as the PC's AHCI disk does: requests wait in a queue in the order they
 * were submitted, reads are with the device several at once, and a write has the device
 * to itself and is finished only when it has been flushed. */

#define VIRTIO_BLK_QUEUE_SIZE 256U /* descriptors in the virtqueue, at most */
#define VIRTIO_BLK_MAX_SLOTS  32U  /* requests with the device at once, at most */

/* The kernel's record of one request that is with the device. */
struct virtio_blk_slot {
    struct block_irq_req *req; /* 0 for a polled request */
    uint32_t ticks;            /* timer ticks since its chain was handed over */
    uint32_t expected;         /* bytes the device must say it wrote into the chain */
    uint16_t data[BLOCK_IRQ_MAX_SEGMENTS]; /* the descriptors that carry its data */
    uint16_t data_count;
};

struct virtio_blk {
    struct block_ops ops;            /* with this disk's capacity; register &ops, this as ctx */
    volatile uint32_t *registers;
    struct virtio_blk_queue *queue;  /* two frames: the virtqueue and what each slot's chain points at */
    uint64_t queue_phys;
    uint16_t queue_size;             /* descriptors in use: a power of two */
    uint16_t slot_count;
    uint16_t last_used;              /* how far the used ring has been read */
    bool flush;                      /* the device has a write cache to flush */
    bool failed;                     /* something went wrong that leaves the queue unusable */
    bool stopped;                    /* failed, and reset: the device no longer touches any buffer */
    bool irq_active;
    bool irq_reported;
    exo_spinlock_t lock;
    uint32_t busy_mask;              /* slots whose request is not finished */
    struct virtio_blk_slot slots[VIRTIO_BLK_MAX_SLOTS];
    uint16_t free_data[VIRTIO_BLK_QUEUE_SIZE]; /* a stack of the data descriptors not in a chain */
    uint16_t free_count;
    struct block_irq_req *writer;    /* the write that has the device to itself */
    bool flushing;                   /* its data is written and its flush is with the device */
    struct block_irq_req *pending[BLOCK_IRQ_QUEUE_SLOTS];
    uint32_t pending_head;
    uint32_t pending_count;
};

enum virtio_blk_probe {
    VIRTIO_BLK_ABSENT,   /* no device in this slot, or a device that is not a disk */
    VIRTIO_BLK_READY,    /* *dev is set up: add it as a boot-disk candidate */
    VIRTIO_BLK_UNUSABLE, /* a disk this driver cannot drive: report it as uninspectable */
};

/* Look at the transport whose registers are at `registers` and, if a disk is behind it,
 * bring it up. Call during single-threaded boot, after the frame allocator is ready. */
enum virtio_blk_probe virtio_blk_probe(struct virtio_blk *dev, volatile uint32_t *registers);

/* The device's interrupt was taken. Call with the kernel lock held, as every completion
 * of a request is made; the interrupt may be let through again when this returns. */
void virtio_blk_interrupt(struct virtio_blk *dev);

/* The machine's part of interrupt-driven I/O, supplied by the code that found the disk:
 * from now on have the device's interrupt call virtio_blk_interrupt(dev). False if the
 * machine cannot, and the disk then stays polled. */
bool virtio_blk_listen(struct virtio_blk *dev);

#endif /* !_ADAPTERS_VIRTIO_VIRTIO_BLK_H_ */
