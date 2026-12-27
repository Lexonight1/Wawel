#ifndef _ADAPTERS_VIRTIO_VIRTIO_MMIO_H_
#define _ADAPTERS_VIRTIO_VIRTIO_MMIO_H_

#include <stdint.h>

/* What every driver of a virtio device behind the memory-mapped transport shares, whether
 * it is in the kernel (the disk) or a task (the keyboard): the transport's registers, the
 * steps of a device's status, and the layout of a split virtqueue (Virtual I/O Device
 * (VIRTIO) Version 1.2, sections 2.1, 2.7 and 4.2.2). */

/* Registers, as offsets in bytes. From REG_CONFIG on they are the device's own. */
enum {
    REG_MAGIC = 0x000, REG_VERSION = 0x004, REG_DEVICE_ID = 0x008,
    REG_DEVICE_FEATURES = 0x010, REG_DEVICE_FEATURES_SEL = 0x014,
    REG_DRIVER_FEATURES = 0x020, REG_DRIVER_FEATURES_SEL = 0x024,
    REG_QUEUE_SEL = 0x030, REG_QUEUE_NUM_MAX = 0x034, REG_QUEUE_NUM = 0x038,
    REG_QUEUE_READY = 0x044, REG_QUEUE_NOTIFY = 0x050,
    REG_INTERRUPT_STATUS = 0x060, REG_INTERRUPT_ACK = 0x064, REG_STATUS = 0x070,
    REG_QUEUE_DESC = 0x080, REG_QUEUE_DRIVER = 0x090, REG_QUEUE_DEVICE = 0x0a0,
    REG_CONFIG = 0x100,
};
#define VIRTIO_MAGIC        0x74726976U /* "virt" */
#define VIRTIO_VERSION      2U          /* the transport of VIRTIO 1.0 and later; 1 is the legacy one */
#define VIRTIO_DEVICE_BLOCK 2U
#define VIRTIO_DEVICE_GPU   16U
#define VIRTIO_DEVICE_INPUT 18U

enum { STATUS_ACKNOWLEDGE = 1, STATUS_DRIVER = 2, STATUS_DRIVER_OK = 4, STATUS_FEATURES_OK = 8,
       STATUS_NEEDS_RESET = 64, STATUS_FAILED = 128 };
/* Why the device interrupted: it returned a chain, or its configuration changed. */
enum { INTERRUPT_USED = 1, INTERRUPT_CONFIG = 2 };

/* Feature bits come in words: word 0 holds bits 0 to 31, word 1 bits 32 to 63. */
#define VIRTIO_F_VERSION_1 (1U << 0)  /* word 1 (bit 32): not a legacy device */

/* The split virtqueue: a table of descriptors, each naming a buffer; a ring in which the
 * driver offers chains of them by their first descriptor; a ring in which the device
 * hands them back. */
enum { DESC_NEXT = 1, DESC_WRITE = 2 }; /* descriptor flags: chained; the device writes it */
struct virtq_desc { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };
struct virtq_used_elem { uint32_t id; uint32_t len; };

#ifdef VIRTIO_UNIT_TEST
/* A host test's device model sees every register access. */
uint32_t virtio_test_read(volatile uint32_t *registers, uint32_t offset);
void virtio_test_write(volatile uint32_t *registers, uint32_t offset, uint32_t value);
#define reg_read virtio_test_read
#define reg_write virtio_test_write
#else
static inline uint32_t reg_read(volatile uint32_t *registers, uint32_t offset) {
    return registers[offset / 4];
}
static inline void reg_write(volatile uint32_t *registers, uint32_t offset, uint32_t value) {
    registers[offset / 4] = value;
}
#endif

static inline void reg_write64(volatile uint32_t *registers, uint32_t offset, uint64_t value) {
    reg_write(registers, offset, (uint32_t)value);
    reg_write(registers, offset + 4, (uint32_t)(value >> 32));
}

/* Tell the device its interrupt was seen. Do it before the used ring is read, so that a
 * chain it returns afterwards raises the interrupt again. */
static inline void virtio_acknowledge_interrupt(volatile uint32_t *registers) {
    reg_write(registers, REG_INTERRUPT_ACK,
              reg_read(registers, REG_INTERRUPT_STATUS) & (INTERRUPT_USED | INTERRUPT_CONFIG));
}

#endif /* !_ADAPTERS_VIRTIO_VIRTIO_MMIO_H_ */
