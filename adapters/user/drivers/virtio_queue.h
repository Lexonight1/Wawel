#ifndef _ADAPTERS_USER_DRIVERS_VIRTIO_QUEUE_H_
#define _ADAPTERS_USER_DRIVERS_VIRTIO_QUEUE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "virtio/virtio_mmio.h"
#ifndef VIRTIO_UNIT_TEST
#include "user/sdk/exo_user.h" /* the task's clock, for the one wait here; a host test brings its own */
#endif

/* A virtio device driven by a task: the handshake that begins it, and one split virtqueue
 * kept in a single frame together with the buffers its descriptors name. The task holds
 * the page of the device's registers and the frame, and knows the frame's physical
 * address, which is what the device is told.
 *
 * Nothing stands between the device and memory on the machines this runs on: a device
 * writes wherever its driver's descriptors say. A task that drives one is trusted with
 * that, as the built-in drivers are. And the device goes on using the queue's frame until
 * it is reset, so the frame must outlive the task: the boot code keeps a reference of its
 * own to the frame it hands a driver. */

#define VIRTIO_QUEUE_SIZE         64U   /* descriptors, at most: what leaves room for buffers */
#define VIRTIO_QUEUE_BUFFER_BYTES 2424U
#define VIRTIO_RESET_TIMEOUT_MS   1000U /* what the kernel's disk driver gives a reset */

struct virtio_queue_frame {
    struct virtq_desc desc[VIRTIO_QUEUE_SIZE];
    struct { uint16_t flags, idx, ring[VIRTIO_QUEUE_SIZE]; } avail;
    _Alignas(4) struct { uint16_t flags, idx; struct virtq_used_elem ring[VIRTIO_QUEUE_SIZE]; } used;
    _Alignas(8) uint8_t buffers[VIRTIO_QUEUE_BUFFER_BYTES]; /* the driver's, to lay out as it likes */
};
_Static_assert(sizeof(struct virtio_queue_frame) == 4096, "the queue and its buffers are one frame");

/* What a driver keeps in the buffers must sit where it may: the buffers begin on an
 * 8-byte boundary of a frame, so a structure at an offset that is a multiple of its own
 * alignment, and of no stricter alignment than 8, is aligned. A driver says so of each
 * structure it puts there with VIRTIO_BUFFER_ALIGNED(), and reaches it through
 * virtio_queue_buffer(), never by casting the bytes: on a machine that insists on
 * alignment a structure in the wrong place is a fault, and the build refuses a cast that
 * raises alignment (-Werror=cast-align). */
#define VIRTIO_BUFFER_ALIGN 8U
_Static_assert(offsetof(struct virtio_queue_frame, buffers) % VIRTIO_BUFFER_ALIGN == 0,
               "the buffers do not begin where the drivers' structures may");
#define VIRTIO_BUFFER_ALIGNED(type, offset) \
    _Static_assert(_Alignof(type) <= VIRTIO_BUFFER_ALIGN && (offset) % _Alignof(type) == 0, \
                   #type " would not be aligned at " #offset " in a queue's buffers")

static inline void *virtio_queue_buffer(struct virtio_queue_frame *frame, uint32_t offset) {
    return frame->buffers + offset;
}

struct virtio_queue {
    volatile uint32_t *registers;
    struct virtio_queue_frame *frame;
    uint64_t frame_phys;
    uint32_t index;     /* which of the device's queues this is */
    uint16_t size;      /* descriptors in use: a power of two */
    uint16_t last_used; /* how far the used ring has been read */
};

/* Reset the device. Once its status reads 0 it no longer touches any memory it was given
 * (VIRTIO 1.2, 2.4). False if that does not happen in the time allowed. */
static inline bool virtio_device_reset(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, 0);
    uint64_t deadline = exo_deadline_ms(VIRTIO_RESET_TIMEOUT_MS);
    for (;;) {
        bool expired = exo_deadline_passed(deadline);
        if (!reg_read(registers, REG_STATUS)) return true;
        if (expired) return false;
        sys_yield();
    }
}

/* The handshake went wrong: tell the device so, as the specification asks. */
static inline void virtio_device_fail(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, reg_read(registers, REG_STATUS) | STATUS_FAILED);
}

/* Begin driving the device of kind `device_id` behind `registers`: reset it and go through
 * the handshake as far as the features (VIRTIO 1.2, 3.1.1, steps 1 to 6). Of what the
 * device offers only "VIRTIO 1" is accepted. After this the driver may read and write the
 * device's own registers, sets up its queues, and calls virtio_device_go(). False if this
 * is another kind of device, one behind the legacy transport, or one that refuses. */
static inline bool virtio_device_begin(volatile uint32_t *registers, uint32_t device_id) {
    if (reg_read(registers, REG_MAGIC) != VIRTIO_MAGIC ||
        reg_read(registers, REG_VERSION) != VIRTIO_VERSION ||
        reg_read(registers, REG_DEVICE_ID) != device_id || !virtio_device_reset(registers)) return false;
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);
    reg_write(registers, REG_DEVICE_FEATURES_SEL, 1);
    bool version_1 = reg_read(registers, REG_DEVICE_FEATURES) & VIRTIO_F_VERSION_1;
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 0);
    reg_write(registers, REG_DRIVER_FEATURES, 0);
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 1);
    reg_write(registers, REG_DRIVER_FEATURES, VIRTIO_F_VERSION_1);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK);
    if (version_1 && (reg_read(registers, REG_STATUS) & STATUS_FEATURES_OK)) return true;
    virtio_device_fail(registers);
    return false;
}

/* Give the device its queue number `index`, in `frame`, whose physical address is
 * frame_phys: the largest size the device takes, up to VIRTIO_QUEUE_SIZE. The descriptors
 * are the caller's to fill. False if the device has no such queue. */
static inline bool virtio_queue_setup(struct virtio_queue *queue, volatile uint32_t *registers,
                                      uint32_t index, struct virtio_queue_frame *frame,
                                      uint64_t frame_phys) {
    reg_write(registers, REG_QUEUE_SEL, index);
    uint32_t size_max = reg_read(registers, REG_QUEUE_NUM_MAX), size = VIRTIO_QUEUE_SIZE;
    while (size > size_max) size /= 2;
    if (!size || reg_read(registers, REG_QUEUE_READY)) return false;
    *queue = (struct virtio_queue){registers, frame, frame_phys, index, (uint16_t)size, 0};
    frame->avail.flags = frame->avail.idx = 0;
    frame->used.flags = frame->used.idx = 0;
    reg_write(registers, REG_QUEUE_NUM, size);
    reg_write64(registers, REG_QUEUE_DESC, frame_phys + offsetof(struct virtio_queue_frame, desc));
    reg_write64(registers, REG_QUEUE_DRIVER, frame_phys + offsetof(struct virtio_queue_frame, avail));
    reg_write64(registers, REG_QUEUE_DEVICE, frame_phys + offsetof(struct virtio_queue_frame, used));
    reg_write(registers, REG_QUEUE_READY, 1);
    return true;
}

/* The queues are set up: the device may use them. */
static inline void virtio_device_go(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS,
              STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);
}

/* Offer the device the chain that starts at descriptor `head`. It looks at the next
 * virtio_queue_notify(). */
static inline void virtio_queue_offer(struct virtio_queue *queue, uint16_t head) {
    struct virtio_queue_frame *frame = queue->frame;
    frame->avail.ring[frame->avail.idx % queue->size] = head;
    /* The device reads the ring entry only after it sees the index move. */
    __atomic_store_n(&frame->avail.idx, (uint16_t)(frame->avail.idx + 1), __ATOMIC_RELEASE);
}

static inline void virtio_queue_notify(const struct virtio_queue *queue) {
    reg_write(queue->registers, REG_QUEUE_NOTIFY, queue->index);
}

/* The next chain the device has handed back, if there is one: its first descriptor and
 * how many bytes the device wrote. Both are the device's word; check the first against
 * the queue's size before it is used. */
static inline bool virtio_queue_take(struct virtio_queue *queue, struct virtq_used_elem *done) {
    struct virtio_queue_frame *frame = queue->frame;
    if (__atomic_load_n(&frame->used.idx, __ATOMIC_ACQUIRE) == queue->last_used) return false;
    *done = frame->used.ring[queue->last_used++ % queue->size];
    return true;
}

#endif /* !_ADAPTERS_USER_DRIVERS_VIRTIO_QUEUE_H_ */
