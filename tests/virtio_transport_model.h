/* A model of the memory-mapped virtio transport, for the host tests of the drivers that
 * tasks run (the keyboard's, the GPU's): the registers every device has, with a check on
 * each step of the handshake. What is behind the transport is the including test's.
 *
 * Before including this, a test defines
 *
 *   static struct virtio_device { VIRTIO_TRANSPORT_FIELDS ...its own... } device;
 *   VIRTIO_MODEL_QUEUE          the one queue its driver uses
 *   static void device_forgets(void);      the device was reset: what it held is gone
 *   static void device_takes_queue(void);  the driver said the queue has something new
 *
 * and VIRTIO_UNIT_TEST, so that the driver's register accesses come here. */
#ifndef VIRTIO_TRANSPORT_MODEL_H
#define VIRTIO_TRANSPORT_MODEL_H

#define VIRTIO_TRANSPORT_FIELDS \
    uint32_t version, device_id, features[2], queue_max;  /* what it is */ \
    uint32_t status, features_sel, driver_sel, accepted[2], queue_num, queue_ready, interrupt; \
    uint64_t desc, avail, used;                            /* what the driver told it */ \
    unsigned resets; \
    bool reset_hangs;        /* a reset leaves its status as it was */ \
    bool refuses_features;   /* it does not take the features the driver accepted */ \
    bool queue_stays_ready;  /* a reset does not take its queue back */

static uint32_t registers_stand_in; /* the address the driver is given; never dereferenced */

/* The parts of the queue the driver set up. */
static inline struct virtq_desc *device_desc(void);
static inline uint16_t *device_avail(void); /* flags, idx, ring[] */
/* The device hands the chain that starts at `id` back, having written `written` bytes. */
static inline void device_returns_chain(uint32_t id, uint32_t written);

#endif

#ifdef VIRTIO_TRANSPORT_MODEL_BODY
static inline struct virtq_desc *device_desc(void) {
    return (struct virtq_desc *)(uintptr_t)device.desc;
}
static inline uint16_t *device_avail(void) {
    return (uint16_t *)(uintptr_t)device.avail;
}
static inline void device_returns_chain(uint32_t id, uint32_t written) {
    uint16_t *used = (uint16_t *)(uintptr_t)device.used;     /* flags, idx, then elements */
    struct virtq_used_elem *elements = (struct virtq_used_elem *)(used + 2);
    elements[used[1] % device.queue_num] = (struct virtq_used_elem){id, written};
    used[1]++;
    device.interrupt |= INTERRUPT_USED;
}

uint32_t virtio_test_read(volatile uint32_t *registers, uint32_t offset) {
    assert(registers == &registers_stand_in);
    switch (offset) {
    case REG_MAGIC: return VIRTIO_MAGIC;
    case REG_VERSION: return device.version;
    case REG_DEVICE_ID: return device.device_id;
    case REG_DEVICE_FEATURES: return device.features[device.features_sel];
    case REG_QUEUE_NUM_MAX: return device.queue_max;
    case REG_QUEUE_READY: return device.queue_ready || device.queue_stays_ready;
    case REG_INTERRUPT_STATUS: return device.interrupt;
    case REG_STATUS: return device.status;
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
            device_forgets();
        } else {
            /* Each step adds bits to the ones before, in the specification's order. */
            assert((value & device.status) == device.status && device.resets);
            if ((value & STATUS_FEATURES_OK) && !(device.status & STATUS_FEATURES_OK)) {
                assert(value & STATUS_DRIVER);
                /* A device refuses features it did not offer, and a driver that is not a
                 * VIRTIO 1 driver. */
                bool acceptable = !(device.accepted[0] & ~device.features[0]) &&
                                  (device.accepted[1] & VIRTIO_F_VERSION_1) && !device.refuses_features;
                if (!acceptable) value &= ~(uint32_t)STATUS_FEATURES_OK;
            }
            if (value & STATUS_DRIVER_OK) assert((device.status & STATUS_FEATURES_OK) && device.queue_ready);
            device.status = value;
        }
        break;
    case REG_DEVICE_FEATURES_SEL: device.features_sel = value; break;
    case REG_DRIVER_FEATURES_SEL: device.driver_sel = value; break;
    case REG_DRIVER_FEATURES:
        assert((device.status & STATUS_DRIVER) && !(device.status & STATUS_FEATURES_OK));
        device.accepted[device.driver_sel] = value;
        break;
    case REG_QUEUE_SEL: assert(value == VIRTIO_MODEL_QUEUE); break;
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
        /* The queue's rings start empty, whatever the frame held before. */
        assert(device_avail()[1] == 0 && ((uint16_t *)(uintptr_t)device.used)[1] == 0);
        device.queue_ready = 1;
        break;
    case REG_QUEUE_NOTIFY:
        assert(value == VIRTIO_MODEL_QUEUE && (device.status & STATUS_DRIVER_OK));
        device_takes_queue();
        break;
    case REG_INTERRUPT_ACK:
        assert(!(value & ~(uint32_t)(INTERRUPT_USED | INTERRUPT_CONFIG)));
        device.interrupt &= ~value;
        break;
    default: fprintf(stderr, "write of register %#x\n", offset); abort();
    }
}
#endif
