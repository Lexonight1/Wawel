#include "virtio_task_queue.h"
#include "virtio_mmio.h"
#include "mm/pmm.h"
#include "memory_map.h"
#include "clock.h"
#include "console.h"
#include "smp.h"

/* A virtio device that a task drives, as far as the kernel keeps it (virtio_task_queue.h,
 * and ports/outbound/device_queue.h for why): the transport's registers, and one queue in
 * a frame of the kernel's. The frame holds the queue's three parts and, behind them, room
 * for the buffers that are copied. No task maps the registers or the frame, so nothing a
 * task writes reaches the device as an address: the descriptors are written here, from
 * frames pinned through the task's own capabilities.
 *
 * That is enough for a device whose requests carry no address but the descriptors'. A
 * device that is told addresses inside a request needs more, and what it needs is the
 * device's own: the kinds of device a task may drive are listed here, each with what is
 * asked of its requests (request_allowed()). A kind that is not listed is not driven.
 *
 * What the device hands back is the device's word and is checked: a request's number
 * against the requests that are with it. */

#define TASK_QUEUES 4U   /* devices that tasks drive at once */
#define QUEUE_SIZE  64U  /* descriptors, at most */
#define COPY_SLOTS  4U   /* copied buffers with the device at once */
#ifndef VIRTIO_TASK_QUEUE_RESET_US
#define VIRTIO_TASK_QUEUE_RESET_US 1000000ULL /* what the kernel's disk driver gives a reset */
#endif

struct queue_frame {
    struct virtq_desc desc[QUEUE_SIZE];
    struct { uint16_t flags, idx, ring[QUEUE_SIZE]; } avail;
    _Alignas(4) struct { uint16_t flags, idx; struct virtq_used_elem ring[QUEUE_SIZE]; } used;
    _Alignas(8) uint8_t copies[COPY_SLOTS][EXO_QUEUE_COPY_MAX];
};
_Static_assert(sizeof(struct queue_frame) <= PAGE_SIZE, "the queue and its copied buffers are one frame");
_Static_assert(QUEUE_SIZE <= 64, "a bit for each descriptor");

/* A request that is with the device, kept under the number of its first descriptor. The
 * descriptors it uses are remembered here: the table is memory the device could write. */
struct request {
    uint8_t descriptor_count; /* 0: no request has this number */
    uint8_t descriptors[EXO_QUEUE_BUFFERS_MAX];
    int8_t copy_slot;         /* -1: it has no copied buffer */
    size_t pin_count;
    struct exo_dma_segment pins[EXO_QUEUE_BUFFERS_MAX];
};

struct task_queue {
    uint64_t transport;       /* 0: this entry is free */
    exo_task_t owner;         /* 0: a reset did not take, and the device is nobody's for good */
    volatile uint32_t *registers;
    uint64_t frame_phys;
    struct queue_frame *frame;
    uint32_t device_id;       /* what kind of device it is */
    uint32_t index;           /* which of the device's queues */
    uint16_t size;            /* descriptors in use: a power of two */
    uint16_t last_used;       /* how far the used ring has been read */
    bool going;               /* the device has been told it may use the queue */
    uint64_t free_descriptors;
    uint8_t free_copies;
    struct request requests[QUEUE_SIZE];
    /* Frames whose addresses the device was given inside a request: its until a reset. */
    size_t kept_count;
    struct exo_dma_segment kept[EXO_QUEUE_ADDRESSES_MAX];
};

static struct task_queue queues[TASK_QUEUES];

#ifdef VIRTIO_UNIT_TEST
uint8_t virtio_test_config_read(volatile uint32_t *registers, uint32_t offset);
void virtio_test_config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value);
#define config_read virtio_test_config_read
#define config_write virtio_test_config_write
#else
/* A device's own registers are read and written a byte at a time. */
static uint8_t config_read(volatile uint32_t *registers, uint32_t offset) {
    return ((volatile uint8_t *)registers)[offset];
}
static void config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value) {
    ((volatile uint8_t *)registers)[offset] = value;
}
#endif

/* A number in a request's bytes, low byte first, as every virtio device has them. */
static uint32_t le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* A virtio GPU (VIRTIO 1.2, 5.7.6.7): the commands a task may give one, and the layout of
 * the one that tells the device where memory is. Every command begins with a header
 * whose first word is its kind. */
enum { GPU_HEADER_BYTES = 24, GPU_ATTACH_ENTRIES_AT = 32, GPU_ATTACH_ENTRY_BYTES = 16,
       GPU_ATTACH_ENTRY_LENGTH_AT = 8, GPU_ATTACH_COUNT_AT = 28 };
enum { GPU_COMMAND_CREATE_2D = 0x0101, GPU_COMMAND_SET_SCANOUT = 0x0103, GPU_COMMAND_FLUSH = 0x0104,
       GPU_COMMAND_TRANSFER_2D = 0x0105, GPU_COMMAND_ATTACH_BACKING = 0x0106 };

/* May this request be put to a GPU? The device reads its command from every buffer it
 * may read, one after the other, and one command (attach backing) is a list of
 * addresses and lengths of memory the device then reads whenever it is asked to. So:
 * all the device reads is one copied buffer, where the task cannot change it and the
 * kernel can look at it; the command is one of the few named here, since one the kernel
 * does not know may carry an address; and in the one that does, every entry's address
 * is one the kernel writes (the address of a frame the task names and the kernel pins),
 * and every entry's length is within that frame. */
static bool gpu_request_allowed(const struct exo_queue_request *request, const uint8_t *copied) {
    uint32_t length = request->buffers[0].length;
    if (!copied || length < GPU_HEADER_BYTES) return false;
    for (uint32_t i = 1; i < request->buffer_count; i++)
        if (!(request->buffers[i].flags & EXO_QUEUE_DEVICE_WRITES)) return false;
    switch (le32(copied)) {
    case GPU_COMMAND_CREATE_2D:
    case GPU_COMMAND_SET_SCANOUT:
    case GPU_COMMAND_FLUSH:
    case GPU_COMMAND_TRANSFER_2D:
        return request->address_count == 0;
    case GPU_COMMAND_ATTACH_BACKING:
        break;
    default:
        return false;
    }
    uint32_t entries = request->address_count;
    if (length != GPU_ATTACH_ENTRIES_AT + entries * GPU_ATTACH_ENTRY_BYTES ||
        le32(copied + GPU_ATTACH_COUNT_AT) != entries) return false;
    for (uint32_t i = 0; i < entries; i++) {
        uint32_t entry = GPU_ATTACH_ENTRIES_AT + i * GPU_ATTACH_ENTRY_BYTES;
        uint32_t entry_length = le32(copied + entry + GPU_ATTACH_ENTRY_LENGTH_AT);
        if (request->addresses[i].offset != entry || !entry_length || entry_length > PAGE_SIZE) return false;
    }
    return true;
}

/* The kinds of device a task may drive, and what is asked of a request to each beyond
 * what is asked of every request. An input device's requests are buffers for the events
 * it reports: they carry no address. */
static bool known_kind(uint32_t device_id) {
    return device_id == VIRTIO_DEVICE_INPUT || device_id == VIRTIO_DEVICE_GPU;
}
static bool request_allowed(uint32_t device_id, const struct exo_queue_request *request, const uint8_t *copied) {
    if (device_id == VIRTIO_DEVICE_GPU) return gpu_request_allowed(request, copied);
    return request->address_count == 0;
}

static struct task_queue *queue_of(exo_task_t owner, uint64_t transport) {
    for (unsigned i = 0; i < TASK_QUEUES; i++)
        if (owner && transport && queues[i].transport == transport && queues[i].owner == owner)
            return &queues[i];
    return 0;
}

/* Once a device's status reads 0 after a reset it touches no memory it was given
 * (VIRTIO 1.2, 2.4). False if that does not happen in the time allowed. */
static bool reset(volatile uint32_t *registers) {
    reg_write(registers, REG_STATUS, 0);
    uint64_t deadline = exo_clock_deadline_us(VIRTIO_TASK_QUEUE_RESET_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (!reg_read(registers, REG_STATUS)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

static void unpin(struct exo_dma_segment *pins, size_t *count) {
    if (!exo_cap_unpin_dma_range(pins, count))
        kprint("[VIRTIO] A task's device: a pinned frame could not be released.\n");
}

/* The device no longer uses anything: let go of every frame pinned for it, and of the
 * queue's own. */
static void release(struct task_queue *queue) {
    for (unsigned i = 0; i < QUEUE_SIZE; i++)
        if (queue->requests[i].descriptor_count) unpin(queue->requests[i].pins, &queue->requests[i].pin_count);
    unpin(queue->kept, &queue->kept_count);
    if (queue->frame_phys) pmm_free_frame(queue->frame_phys);
    *queue = (struct task_queue){0};
}

/* Reset the device and release what it held. If the reset does not take, the device may
 * go on reading and writing what it was given: all of it stays pinned, for good, and the
 * device is nobody's from then on. */
static int end(struct task_queue *queue) {
    if (reset(queue->registers)) {
        release(queue);
        return 0;
    }
    kprint("[VIRTIO] A task's device did not reset; its memory is retained.\n");
    queue->owner = 0;
    return EXO_QUEUE_EIO;
}

int virtio_task_queue_begin(exo_task_t owner, uint64_t transport, uint32_t device_id, uint32_t queue_index) {
    struct task_queue *queue = 0;
    if (!owner || !transport || !known_kind(device_id)) return EXO_QUEUE_EINVAL;
    for (unsigned i = 0; i < TASK_QUEUES; i++) {
        if (queues[i].transport != transport) continue;
        /* Another task drives it, or its last reset did not take and it is nobody's.
         * Its own driver begins again from a reset. */
        if (queues[i].owner != owner) return EXO_QUEUE_EINVAL;
        if (end(&queues[i]) != 0) return EXO_QUEUE_EIO;
    }
    for (unsigned i = 0; i < TASK_QUEUES && !queue; i++)
        if (!queues[i].transport) queue = &queues[i];
    if (!queue) return EXO_QUEUE_EAGAIN;

    volatile uint32_t *registers = arch_phys_ptr(transport);
    if (reg_read(registers, REG_MAGIC) != VIRTIO_MAGIC || reg_read(registers, REG_VERSION) != VIRTIO_VERSION ||
        reg_read(registers, REG_DEVICE_ID) != device_id) return EXO_QUEUE_EINVAL;
    if (!reset(registers)) return EXO_QUEUE_EIO;

    /* The handshake as far as the features (VIRTIO 1.2, 3.1.1, steps 1 to 6). Of what the
     * device offers only "VIRTIO 1" is accepted: with any feature that changes what an
     * address means, the checks here would be checks of something else. */
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);
    reg_write(registers, REG_DEVICE_FEATURES_SEL, 1);
    bool version_1 = reg_read(registers, REG_DEVICE_FEATURES) & VIRTIO_F_VERSION_1;
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 0);
    reg_write(registers, REG_DRIVER_FEATURES, 0);
    reg_write(registers, REG_DRIVER_FEATURES_SEL, 1);
    reg_write(registers, REG_DRIVER_FEATURES, VIRTIO_F_VERSION_1);
    reg_write(registers, REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK);
    bool accepted = version_1 && (reg_read(registers, REG_STATUS) & STATUS_FEATURES_OK);

    /* The queue: the largest size the device takes, up to QUEUE_SIZE, and not one the
     * device says is in use. Its frame is the kernel's. */
    uint32_t size = QUEUE_SIZE;
    bool usable = false;
    if (accepted) {
        reg_write(registers, REG_QUEUE_SEL, queue_index);
        uint32_t size_max = reg_read(registers, REG_QUEUE_NUM_MAX);
        while (size > size_max) size /= 2;
        usable = size && !reg_read(registers, REG_QUEUE_READY);
    }
    uint64_t frame_phys = usable ? pmm_alloc_frame() : 0;
    if (!frame_phys) {
        reg_write(registers, REG_STATUS, reg_read(registers, REG_STATUS) | STATUS_FAILED);
        return usable ? EXO_QUEUE_EAGAIN : EXO_QUEUE_EINVAL;
    }

    struct queue_frame *frame = arch_phys_ptr(frame_phys);
    volatile uint8_t *bytes = (volatile uint8_t *)frame;
    for (size_t i = 0; i < PAGE_SIZE; i++) bytes[i] = 0;
    *queue = (struct task_queue){
        .transport = transport, .owner = owner, .registers = registers, .frame_phys = frame_phys,
        .frame = frame, .device_id = device_id, .index = queue_index, .size = (uint16_t)size,
        .free_descriptors = size == 64 ? ~0ULL : (1ULL << size) - 1,
        .free_copies = (1U << COPY_SLOTS) - 1,
    };
    reg_write(registers, REG_QUEUE_NUM, size);
    reg_write64(registers, REG_QUEUE_DESC, frame_phys + offsetof(struct queue_frame, desc));
    reg_write64(registers, REG_QUEUE_DRIVER, frame_phys + offsetof(struct queue_frame, avail));
    reg_write64(registers, REG_QUEUE_DEVICE, frame_phys + offsetof(struct queue_frame, used));
    reg_write(registers, REG_QUEUE_READY, 1);
    return (int)size;
}

int virtio_task_queue_config(exo_task_t owner, uint64_t transport, uint32_t offset, bool write, uint8_t value) {
    struct task_queue *queue = queue_of(owner, transport);
    if (!queue || offset >= EXO_QUEUE_CONFIG_BYTES) return EXO_QUEUE_EINVAL;
    if (!write) return config_read(queue->registers, REG_CONFIG + offset);
    config_write(queue->registers, REG_CONFIG + offset, value);
    return 0;
}

int virtio_task_queue_go(exo_task_t owner, uint64_t transport) {
    struct task_queue *queue = queue_of(owner, transport);
    if (!queue || queue->going) return EXO_QUEUE_EINVAL;
    reg_write(queue->registers, REG_STATUS,
              STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);
    queue->going = true;
    /* Requests put in before this are the device's to look at now. */
    if (queue->frame->avail.idx) reg_write(queue->registers, REG_QUEUE_NOTIFY, queue->index);
    return 0;
}

/* Is the request one the kernel can put in: its counts and flags, the buffers the device
 * reads before those it writes, a copied buffer the first and no longer than its place,
 * each address inside the copied buffer? Where a buffer lies is not looked at here:
 * pinning refuses one that is not within a page of the task's, and a frame the device is
 * told of is pinned whole, which refuses an address that does not start a page. */
static bool well_formed(const struct exo_queue_request *request) {
    if (!request->buffer_count || request->buffer_count > EXO_QUEUE_BUFFERS_MAX ||
        request->address_count > EXO_QUEUE_ADDRESSES_MAX) return false;
    bool copied = request->buffers[0].flags & EXO_QUEUE_COPIED, device_writes = false;
    if (request->address_count && !copied) return false;
    for (uint32_t i = 0; i < request->buffer_count; i++) {
        const struct exo_queue_buffer *buffer = &request->buffers[i];
        bool writes = buffer->flags & EXO_QUEUE_DEVICE_WRITES;
        if ((buffer->flags & ~(uint32_t)(EXO_QUEUE_DEVICE_WRITES | EXO_QUEUE_COPIED)) || !buffer->length ||
            (device_writes && !writes)) return false;
        device_writes = writes;
        if ((buffer->flags & EXO_QUEUE_COPIED) && (i || writes || buffer->length > EXO_QUEUE_COPY_MAX))
            return false;
    }
    for (uint32_t i = 0; i < request->address_count; i++) {
        const struct exo_queue_address *address = &request->addresses[i];
        if (address->reserved || address->offset > request->buffers[0].length ||
            request->buffers[0].length - address->offset < sizeof(uint64_t)) return false;
    }
    return true;
}

static unsigned lowest_bit(uint64_t bits) {
    unsigned bit = 0;
    while (!(bits & 1)) {
        bits >>= 1;
        bit++;
    }
    return bit;
}

int virtio_task_queue_submit(exo_task_t owner, uint64_t space, uint64_t transport,
                             const struct exo_queue_request *request, const uint8_t *copied) {
    struct task_queue *queue = queue_of(owner, transport);
    if (!queue || !well_formed(request)) return EXO_QUEUE_EINVAL;
    bool has_copy = request->buffers[0].flags & EXO_QUEUE_COPIED;
    if (has_copy && !copied) return EXO_QUEUE_EINVAL;
    if (!request_allowed(queue->device_id, request, has_copy ? copied : 0)) return EXO_QUEUE_EINVAL;

    /* Room first: descriptors, a place for the copy, places for the frames to keep. */
    uint64_t free_descriptors = queue->free_descriptors;
    uint8_t descriptors[EXO_QUEUE_BUFFERS_MAX];
    for (uint32_t i = 0; i < request->buffer_count; i++) {
        if (!free_descriptors) return EXO_QUEUE_EAGAIN;
        descriptors[i] = (uint8_t)lowest_bit(free_descriptors);
        free_descriptors &= free_descriptors - 1;
    }
    if (has_copy && !queue->free_copies) return EXO_QUEUE_EAGAIN;
    if (request->address_count > EXO_QUEUE_ADDRESSES_MAX - queue->kept_count) return EXO_QUEUE_EAGAIN;

    /* Every frame the device is to be told of, pinned through the capability the task
     * holds for it: one it does not hold, or may not use that way, ends the request. */
    struct request *entry = &queue->requests[descriptors[0]];
    *entry = (struct request){.copy_slot = -1};
    size_t kept_before = queue->kept_count;
    uint64_t buffer_phys[EXO_QUEUE_BUFFERS_MAX];
    bool pinned = true;
    for (uint32_t i = has_copy ? 1 : 0; pinned && i < request->buffer_count; i++) {
        const struct exo_queue_buffer *buffer = &request->buffers[i];
        cap_id_t pin = exo_cap_pin_dma_frame(owner, space, buffer->vaddr, buffer->length,
                                             buffer->flags & EXO_QUEUE_DEVICE_WRITES, &buffer_phys[i]);
        pinned = pin != EXO_INVALID_CAP;
        if (pinned) entry->pins[entry->pin_count++] = (struct exo_dma_segment){pin, buffer_phys[i], buffer->length};
    }
    for (uint32_t i = 0; pinned && i < request->address_count; i++) {
        uint64_t phys;
        cap_id_t pin = exo_cap_pin_dma_frame(owner, space, request->addresses[i].vaddr, PAGE_SIZE, true, &phys);
        pinned = pin != EXO_INVALID_CAP;
        if (pinned) queue->kept[queue->kept_count++] = (struct exo_dma_segment){pin, phys, PAGE_SIZE};
    }
    if (!pinned) {
        unpin(entry->pins, &entry->pin_count);
        while (queue->kept_count > kept_before) {
            size_t one = 1;
            unpin(&queue->kept[--queue->kept_count], &one);
        }
        return EXO_QUEUE_EINVAL;
    }

    /* The copy, with the addresses written into it by the kernel, low byte first. */
    if (has_copy) {
        entry->copy_slot = (int8_t)lowest_bit(queue->free_copies);
        queue->free_copies &= (uint8_t)~(1U << entry->copy_slot);
        uint8_t *copy = queue->frame->copies[entry->copy_slot];
        for (uint32_t i = 0; i < request->buffers[0].length; i++) copy[i] = copied[i];
        for (uint32_t i = 0; i < request->address_count; i++) {
            uint64_t phys = queue->kept[kept_before + i].phys_addr;
            for (unsigned byte = 0; byte < sizeof(phys); byte++)
                copy[request->addresses[i].offset + byte] = (uint8_t)(phys >> (8 * byte));
        }
        buffer_phys[0] = queue->frame_phys + offsetof(struct queue_frame, copies) +
                         (uint64_t)entry->copy_slot * EXO_QUEUE_COPY_MAX;
    }

    /* The chain of descriptors, and the request offered to the device. */
    for (uint32_t i = 0; i < request->buffer_count; i++) {
        bool last = i + 1 == request->buffer_count;
        queue->frame->desc[descriptors[i]] = (struct virtq_desc){
            buffer_phys[i], request->buffers[i].length,
            (uint16_t)((request->buffers[i].flags & EXO_QUEUE_DEVICE_WRITES ? DESC_WRITE : 0) | (last ? 0 : DESC_NEXT)),
            last ? 0 : descriptors[i + 1]};
        entry->descriptors[i] = descriptors[i];
    }
    entry->descriptor_count = (uint8_t)request->buffer_count;
    queue->free_descriptors = free_descriptors;
    queue->frame->avail.ring[queue->frame->avail.idx % queue->size] = descriptors[0];
    /* The device reads the ring entry only after it sees the index move. */
    __atomic_store_n(&queue->frame->avail.idx, (uint16_t)(queue->frame->avail.idx + 1), __ATOMIC_RELEASE);
    if (queue->going) reg_write(queue->registers, REG_QUEUE_NOTIFY, queue->index);
    return descriptors[0];
}

int virtio_task_queue_take(exo_task_t owner, uint64_t transport, struct exo_queue_done *done) {
    struct task_queue *queue = queue_of(owner, transport);
    if (!queue) return EXO_QUEUE_EINVAL;
    /* Before the used ring is read, so that a request handed back afterwards raises the
     * interrupt again. */
    virtio_acknowledge_interrupt(queue->registers);
    if (__atomic_load_n(&queue->frame->used.idx, __ATOMIC_ACQUIRE) == queue->last_used) return 0;
    struct virtq_used_elem element = queue->frame->used.ring[queue->last_used++ % queue->size];
    /* The device's word: a number that is no request's with it is a device gone wrong. */
    if (element.id >= queue->size || !queue->requests[element.id].descriptor_count) return EXO_QUEUE_EIO;

    struct request *entry = &queue->requests[element.id];
    unpin(entry->pins, &entry->pin_count);
    for (unsigned i = 0; i < entry->descriptor_count; i++) queue->free_descriptors |= 1ULL << entry->descriptors[i];
    if (entry->copy_slot >= 0) queue->free_copies |= (uint8_t)(1U << entry->copy_slot);
    *entry = (struct request){0};
    *done = (struct exo_queue_done){element.id, element.len};
    return 1;
}

int virtio_task_queue_end(exo_task_t owner, uint64_t transport) {
    struct task_queue *queue = queue_of(owner, transport);
    return queue ? end(queue) : EXO_QUEUE_EINVAL;
}

void virtio_task_queue_task_exit(exo_task_t task) {
    for (unsigned i = 0; i < TASK_QUEUES; i++) {
        if (task && queues[i].transport && queues[i].owner == task) end(&queues[i]);
    }
}
