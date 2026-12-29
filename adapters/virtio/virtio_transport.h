#ifndef _ADAPTERS_VIRTIO_VIRTIO_TRANSPORT_H_
#define _ADAPTERS_VIRTIO_VIRTIO_TRANSPORT_H_

#include <stdbool.h>
#include "virtio_mmio.h"
#include "clock.h"
#include "smp.h"

/* What the kernel does to any virtio device behind the memory-mapped transport, once,
 * for the disk it drives itself (virtio_blk.c) and for the devices tasks drive through
 * a queue it keeps (virtio_task_queue.c): the reset, the steps of initialization, where
 * a queue is, and the two rings. What a request is, and whose memory it names, is each
 * of theirs. The steps are those of VIRTIO 1.2, 3.1.1; the rings are 2.7. */

#ifndef VIRTIO_RESET_US
#define VIRTIO_RESET_US 1000000ULL /* what the PC's AHCI engine gets to stop */
#endif

/* Reset the device. Once its status reads 0 it no longer touches a queue or any buffer
 * it was given (2.4.1, 2.4.2). False if that does not happen within the time allowed. */
static inline bool virtio_reset(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, 0);
    uint64_t deadline = exo_clock_deadline_us(VIRTIO_RESET_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (!reg_read(registers, REG_STATUS)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

/* The driver has given up on the device, and says so as the specification asks. */
static inline void virtio_give_up(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, reg_read(registers, REG_STATUS) | STATUS_FAILED);
}

/* Initialization as far as the features (steps 2 to 6), of a device just reset. Of the features
 * of the device's own kind (word 0) those in `wanted` that it offers are taken, and
 * "VIRTIO 1", without which this is not a device the kernel drives; nothing else is,
 * since a feature that changes what an address means would make every check of one a
 * check of something else. *taken is what was taken of word 0. False if the device is a
 * legacy one or does not accept what was taken. */
static inline bool virtio_begin(volatile uint32_t *registers, uint32_t wanted, uint32_t *taken) {
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);
    reg_write(registers, REG_DEVICE_FEATURES_SEL, 0);
    *taken = reg_read(registers, REG_DEVICE_FEATURES) & wanted;
    reg_write(registers, REG_DEVICE_FEATURES_SEL, 1);
    if (!(reg_read(registers, REG_DEVICE_FEATURES) & VIRTIO_F_VERSION_1)) return false;
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 0);
    reg_write(registers, REG_DRIVER_FEATURES, *taken);
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 1);
    reg_write(registers, REG_DRIVER_FEATURES, VIRTIO_F_VERSION_1);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK);
    return reg_read(registers, REG_STATUS) & STATUS_FEATURES_OK;
}

/* How large queue `index` is to be: the largest size the device takes, up to `largest`
 * (a queue's size is a power of two, and so is `largest`); 0 if the device takes none or
 * says the queue is in use. The queue stays the selected one. */
static inline uint32_t virtio_queue_size(volatile uint32_t *registers, uint32_t index, uint32_t largest) {
    reg_write(registers, REG_QUEUE_SEL, index);
    uint32_t most = reg_read(registers, REG_QUEUE_NUM_MAX), size = largest;
    while (size > most) size /= 2;
    return reg_read(registers, REG_QUEUE_READY) ? 0 : size;
}

/* Tell the device the selected queue's size and where its three parts are, and that it
 * is ready. */
static inline void virtio_queue_place(volatile uint32_t *registers, uint32_t size, uint64_t descriptors,
                                      uint64_t offered, uint64_t handed_back) {
    reg_write(registers, REG_QUEUE_NUM, size);
    reg_write64(registers, REG_QUEUE_DESC, descriptors);
    reg_write64(registers, REG_QUEUE_DRIVER, offered);
    reg_write64(registers, REG_QUEUE_DEVICE, handed_back);
    reg_write(registers, REG_QUEUE_READY, 1);
}

/* The device may use its queues from now on (step 8). */
static inline void virtio_go(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS,
              STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);
}

/* Offer the device the chain that begins at descriptor `head`: into the ring of `size`
 * entries whose index is *index. The device reads the entry only after it sees the index
 * move, so the index is stored last and in order. Telling the device is the caller's. */
static inline void virtq_offer(uint16_t *ring, uint16_t *index, uint32_t size, uint16_t head) {
    ring[*index % size] = head;
    __atomic_store_n(index, (uint16_t)(*index + 1), __ATOMIC_RELEASE);
}

/* The next chain the device has handed back, if there is one: from the ring of `size`
 * entries whose index the device moves, read as far as *seen so far. What it names is
 * the device's word, and the caller's to check. */
static inline bool virtq_handed_back(const struct virtq_used_elem *ring, const uint16_t *index,
                                     uint32_t size, uint16_t *seen, struct virtq_used_elem *chain) {
    if (__atomic_load_n(index, __ATOMIC_ACQUIRE) == *seen) return false;
    *chain = ring[(*seen)++ % size];
    return true;
}

#endif /* !_ADAPTERS_VIRTIO_VIRTIO_TRANSPORT_H_ */
