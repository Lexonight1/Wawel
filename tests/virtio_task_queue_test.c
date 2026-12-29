/* Host test of the kernel's side of a virtio device that a task drives
 * (adapters/virtio/virtio_task_queue.c), against a model of the device: the memory-mapped
 * transport's registers with a check on each step of the handshake, the device's own
 * registers, and its queue. The task's memory is a model too: the frames it holds, each
 * readable or writable, and how often each is pinned.
 *
 * What the test is for above all: whatever a task asks, every address the device is given
 * lies in a frame of the task's that is pinned at that moment, or in the kernel's own
 * frame. The device model checks that of every descriptor it is offered. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIRTIO_UNIT_TEST
#define VIRTIO_RESET_US 4ULL /* a wait of four clock readings: the clock ticks when read */
#include "../adapters/virtio/virtio_task_queue.c"
#include "virtio_transport_model.h"

enum { OWNER = 7, OTHER = 9, SPACE = 0x1000 };
#define PAGE 4096U

/* The device. */
static struct virtio_device {
    VIRTIO_TRANSPORT_FIELDS
    uint8_t config[EXO_QUEUE_CONFIG_BYTES];
    uint16_t seen;                 /* how far it has read the avail ring */
    unsigned notified, offered;    /* notifications it got, chains it was offered */
    struct { uint16_t head; unsigned count; struct virtq_desc desc[EXO_QUEUE_BUFFERS_MAX]; } last;
} device;
#define VIRTIO_MODEL_QUEUE 0

/* The kernel's frames: the test hands them out and knows where they are. */
static uint8_t *kernel_frame;
static unsigned kernel_frames;
static bool out_of_memory;
uint64_t pmm_alloc_frame(void) {
    if (out_of_memory) return 0;
    assert(!kernel_frame);
    kernel_frame = aligned_alloc(PAGE, PAGE);
    assert(kernel_frame);
    memset(kernel_frame, 0xA5, PAGE); /* a frame is not clear when it is handed out */
    kernel_frames++;
    return (uint64_t)(uintptr_t)kernel_frame;
}
void pmm_free_frame(uint64_t frame) {
    assert(kernel_frame && frame == (uint64_t)(uintptr_t)kernel_frame);
    free(kernel_frame);
    kernel_frame = 0;
    kernel_frames--;
}
uint64_t arch_clock_us(void) { static uint64_t now; return now++; }
void arch_cpu_pause(void) {}
static unsigned said;
void kprint(const char *text) { (void)text; said++; }

/* The task's memory: pages of its address space, each backed by a frame it holds. */
enum { HELD = 24 };
static struct held { uint64_t vaddr; uint8_t *frame; bool writable; unsigned pins; } held[HELD];
static unsigned pins_out;       /* pins taken and not released */
static bool unpin_fails;

static struct held *page_at(uint64_t vaddr) {
    for (unsigned i = 0; i < HELD; i++)
        if (held[i].frame && held[i].vaddr == (vaddr & ~(uint64_t)(PAGE - 1))) return &held[i];
    return 0;
}
static uint8_t *hold(uint64_t vaddr, bool writable) {
    for (unsigned i = 0; i < HELD; i++) {
        if (held[i].frame) continue;
        held[i] = (struct held){vaddr, aligned_alloc(PAGE, PAGE), writable, 0};
        assert(held[i].frame);
        memset(held[i].frame, 0, PAGE);
        return held[i].frame;
    }
    abort();
}
cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t vaddr, size_t length,
                               bool device_writes, uint64_t *phys_addr) {
    struct held *page = owner == OWNER && space == SPACE ? page_at(vaddr) : 0;
    uint64_t offset = vaddr & (PAGE - 1);
    if (!page || !length || length > PAGE - offset || (device_writes && !page->writable)) return EXO_INVALID_CAP;
    page->pins++;
    pins_out++;
    *phys_addr = (uint64_t)(uintptr_t)page->frame + offset;
    return (cap_id_t)(page - held) + 1;
}
bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count) {
    if (unpin_fails) return false;
    while (*count) {
        struct exo_dma_segment *segment = &segments[*count - 1];
        assert(segment->pin >= 1 && segment->pin <= HELD && held[segment->pin - 1].pins);
        held[segment->pin - 1].pins--;
        pins_out--;
        *segment = (struct exo_dma_segment){0};
        (*count)--;
    }
    return true;
}

static void device_forgets(void) {
    device.seen = 0;
}

/* The property: an address the device is given is in a frame of the task's that is
 * pinned now, and writable if the device is to write it, or in the kernel's frame. */
static void check_address(uint64_t address, uint32_t length, bool device_writes) {
    uintptr_t start = (uintptr_t)address;
    if (kernel_frame && start >= (uintptr_t)kernel_frame && start + length <= (uintptr_t)kernel_frame + PAGE) {
        assert(!device_writes); /* what the kernel copies in, the device only reads */
        return;
    }
    for (unsigned i = 0; i < HELD; i++) {
        if (!held[i].frame || start < (uintptr_t)held[i].frame || start + length > (uintptr_t)held[i].frame + PAGE)
            continue;
        assert(held[i].pins && (!device_writes || held[i].writable));
        return;
    }
    fprintf(stderr, "the device was given an address in memory that is not the task's\n");
    abort();
}

/* The driver said the queue has something new: the device looks at every chain. */
static void device_takes_queue(void) {
    const uint16_t *avail = device_avail();
    const struct virtq_desc *desc = device_desc();
    device.notified++;
    while (device.seen != avail[1]) {
        uint16_t head = avail[2 + device.seen++ % device.queue_num], at = head;
        bool writes = false;
        device.last.head = head;
        device.last.count = 0;
        for (;;) {
            assert(at < device.queue_num && device.last.count < EXO_QUEUE_BUFFERS_MAX);
            bool this_writes = desc[at].flags & DESC_WRITE;
            assert(!(writes && !this_writes)); /* what it reads comes before what it writes */
            writes = this_writes;
            check_address(desc[at].addr, desc[at].len, this_writes);
            device.last.desc[device.last.count++] = desc[at];
            if (!(desc[at].flags & DESC_NEXT)) break;
            at = desc[at].next;
        }
        device.offered++;
    }
}

uint8_t virtio_test_config_read(volatile uint32_t *registers, uint32_t offset) {
    assert(registers == &registers_stand_in && offset >= REG_CONFIG && offset < REG_CONFIG + sizeof(device.config));
    return device.config[offset - REG_CONFIG];
}
void virtio_test_config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value) {
    assert(registers == &registers_stand_in && offset >= REG_CONFIG && offset < REG_CONFIG + sizeof(device.config));
    assert(device.status & STATUS_DRIVER); /* not before the driver has said it is one */
    device.config[offset - REG_CONFIG] = value;
}

#define VIRTIO_TRANSPORT_MODEL_BODY
#include "virtio_transport_model.h"

#define TRANSPORT ((uint64_t)(uintptr_t)&registers_stand_in)
enum { A = 0x40000000, B = 0x40001000, READ_ONLY = 0x40002000, NOT_HELD = 0x40003000, BACKING = 0x40010000 };
static uint8_t *page_a, *page_b, *page_read_only, *backing[EXO_QUEUE_ADDRESSES_MAX + 1];

/* A device with a queue of up to `queue_max`, a task with its memory, nothing begun. */
static uint32_t device_kind = VIRTIO_DEVICE_INPUT;
static void fresh(uint32_t queue_max) {
    if (kernel_frame) pmm_free_frame((uint64_t)(uintptr_t)kernel_frame);
    for (unsigned i = 0; i < HELD; i++) free(held[i].frame);
    memset(held, 0, sizeof(held));
    memset(queues, 0, sizeof(queues));
    memset(&device, 0, sizeof(device));
    pins_out = said = 0;
    unpin_fails = out_of_memory = false;
    device.version = VIRTIO_VERSION;
    device.device_id = device_kind;
    device.features[0] = 0xFFFFFFFF;      /* every feature of its own kind, of which none is to be taken */
    device.features[1] = VIRTIO_F_VERSION_1;
    device.queue_max = queue_max;
    device.status = 0xFF; /* whatever it was doing before */
    page_a = hold(A, true);
    page_b = hold(B, true);
    page_read_only = hold(READ_ONLY, false);
    for (unsigned i = 0; i <= EXO_QUEUE_ADDRESSES_MAX; i++) backing[i] = hold(BACKING + i * PAGE, true);
}

static int begin(void) {
    return virtio_task_queue_begin(OWNER, TRANSPORT, device_kind, 0);
}
static void started(uint32_t queue_max) {
    fresh(queue_max);
    assert(begin() > 0 && virtio_task_queue_go(OWNER, TRANSPORT) == 0);
}
static struct exo_queue_request one(uint64_t vaddr, uint32_t length, uint32_t flags) {
    struct exo_queue_request request = {.buffer_count = 1};
    request.buffers[0] = (struct exo_queue_buffer){vaddr, length, flags};
    return request;
}
static int submit(const struct exo_queue_request *request, const uint8_t *copied) {
    return virtio_task_queue_submit(OWNER, SPACE, TRANSPORT, request, copied);
}

/* Beginning: the handshake in the specification's order (the model checks each step),
 * the queue in a frame of the kernel's, cleared, and every way it is refused. */
static void test_begin(void) {
    fresh(64);
    assert(begin() == 64 && device.resets == 1 && kernel_frames == 1);
    assert(device.status == (STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK));
    assert(device.accepted[0] == 0 && device.accepted[1] == VIRTIO_F_VERSION_1); /* nothing else it offers */
    assert(device.queue_ready && device.queue_num == 64);
    /* The queue's three parts are in the kernel's frame and nowhere else. */
    uintptr_t frame = (uintptr_t)kernel_frame;
    assert(device.desc == frame && device.avail > frame && device.used > device.avail && device.used < frame + PAGE);
    for (unsigned i = 0; i < PAGE; i++) assert(kernel_frame[i] == 0);
    assert(virtio_task_queue_go(OWNER, TRANSPORT) == 0 && (device.status & STATUS_DRIVER_OK) && !device.notified);
    assert(virtio_task_queue_go(OWNER, TRANSPORT) == EXO_QUEUE_EINVAL); /* once */

    /* A device with a smaller queue gets a smaller one; one with none is refused. */
    fresh(16);
    assert(begin() == 16 && device.queue_num == 16);
    fresh(1);
    assert(begin() == 1 && device.queue_num == 1);
    fresh(0);
    assert(begin() == EXO_QUEUE_EINVAL && (device.status & STATUS_FAILED) && !kernel_frames);

    /* Another kind of device, a legacy transport, a device that refuses the features, a
     * queue it says is in use already: refused, with no frame left behind. */
    fresh(64);
    assert(virtio_task_queue_begin(OWNER, TRANSPORT, VIRTIO_DEVICE_GPU, 0) == EXO_QUEUE_EINVAL && !device.resets);
    device.version = 1;
    assert(begin() == EXO_QUEUE_EINVAL && !device.resets);
    fresh(64);
    device.refuses_features = true;
    assert(begin() == EXO_QUEUE_EINVAL && (device.status & STATUS_FAILED) && !kernel_frames);
    fresh(64);
    device.features[1] = 0; /* not a VIRTIO 1 device */
    assert(begin() == EXO_QUEUE_EINVAL && (device.status & STATUS_FAILED) && !kernel_frames);
    fresh(64);
    device.queue_stays_ready = true;
    assert(begin() == EXO_QUEUE_EINVAL && (device.status & STATUS_FAILED) && !kernel_frames);
    fresh(64);
    out_of_memory = true; /* no frame for the queue: said to the device, and to be tried again */
    assert(begin() == EXO_QUEUE_EAGAIN && (device.status & STATUS_FAILED) && !device.queue_ready);
    out_of_memory = false;
    assert(begin() == 64);
    fresh(64);
    device.reset_hangs = true;
    assert(begin() == EXO_QUEUE_EIO && !kernel_frames);
    assert(virtio_task_queue_begin(0, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_begin(OWNER, 0, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    /* A kind of device the kernel has no rules for is not driven, whatever it says it is:
     * a disk, a network card, a kind that does not exist. */
    for (uint32_t kind = 0; kind < 64; kind++) {
        if (kind == VIRTIO_DEVICE_INPUT || kind == VIRTIO_DEVICE_GPU) continue;
        fresh(64);
        device.device_id = kind;
        assert(virtio_task_queue_begin(OWNER, TRANSPORT, kind, 0) == EXO_QUEUE_EINVAL && !device.resets && !kernel_frames);
    }
    device_kind = VIRTIO_DEVICE_GPU;
    fresh(64);
    assert(begin() == 64 && virtio_task_queue_begin(OWNER, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    device_kind = VIRTIO_DEVICE_INPUT;

    /* One task drives a device: another is refused everything, and changes nothing. */
    started(64);
    unsigned resets = device.resets;
    struct exo_queue_request request = one(A, 8, 0);
    struct exo_queue_done done;
    assert(virtio_task_queue_begin(OTHER, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_config(OTHER, TRANSPORT, 0, false, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_submit(OTHER, SPACE, TRANSPORT, &request, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_take(OTHER, TRANSPORT, &done) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_go(OTHER, TRANSPORT) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_end(OTHER, TRANSPORT) == EXO_QUEUE_EINVAL);
    virtio_task_queue_task_exit(OTHER);
    assert(device.resets == resets && kernel_frames == 1 && !device.offered);
    /* Its own driver begins again from a reset, with a fresh queue. */
    assert(submit(&request, 0) == 0 && pins_out == 1);
    assert(begin() == 64 && device.resets == resets + 2 && pins_out == 0 && kernel_frames == 1);
}

/* The device's own registers, a byte at a time, and no further than they go. */
static void test_config(void) {
    fresh(64);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 0, false, 0) == EXO_QUEUE_EINVAL); /* not begun */
    assert(begin() == 64);
    device.config[0] = 0x12;
    device.config[255] = 0xFE;
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 0, false, 0) == 0x12);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 255, false, 0) == 0xFE);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 3, true, 0x7B) == 0 && device.config[3] == 0x7B);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 255, true, 0x80) == 0 && device.config[255] == 0x80);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 256, false, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, 256, true, 1) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_config(OWNER, TRANSPORT, UINT32_MAX, true, 1) == EXO_QUEUE_EINVAL);
}

/* A request of the task's own buffers: the device is told where each frame is, how long
 * the buffer, and whether it may write it; the frames are pinned until it comes back. */
static void test_requests(void) {
    started(64);
    struct exo_queue_request request = {.buffer_count = 3};
    request.buffers[0] = (struct exo_queue_buffer){A + 16, 100, 0};
    request.buffers[1] = (struct exo_queue_buffer){READ_ONLY + 4000, 96, 0}; /* to the page's last byte */
    request.buffers[2] = (struct exo_queue_buffer){B, PAGE, EXO_QUEUE_DEVICE_WRITES};
    int number = submit(&request, 0);
    assert(number == 0 && device.offered == 1 && device.notified == 1 && pins_out == 3);
    assert(device.last.head == 0 && device.last.count == 3);
    assert(device.last.desc[0].addr == (uintptr_t)page_a + 16 && device.last.desc[0].len == 100 &&
           device.last.desc[0].flags == DESC_NEXT);
    assert(device.last.desc[1].addr == (uintptr_t)page_read_only + 4000 && device.last.desc[1].len == 96 &&
           device.last.desc[1].flags == DESC_NEXT);
    assert(device.last.desc[2].addr == (uintptr_t)page_b && device.last.desc[2].len == PAGE &&
           device.last.desc[2].flags == DESC_WRITE);

    /* A second one while the first is out: other descriptors, its own number. */
    struct exo_queue_request second = one(A + 200, 8, EXO_QUEUE_DEVICE_WRITES);
    assert(submit(&second, 0) == 3 && device.last.head == 3 && pins_out == 4);

    /* Nothing back yet. Then the second, then the first: in the device's order, each
     * with what the device says it wrote, its frames released as it is taken. */
    struct exo_queue_done done = {99, 99};
    device.interrupt = INTERRUPT_USED;
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 0 && done.request == 99 && !device.interrupt);
    device_returns_chain(3, 8);
    device_returns_chain(0, 4096);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && done.request == 3 && done.written == 8);
    assert(!device.interrupt && pins_out == 3);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && done.request == 0 && done.written == 4096);
    assert(pins_out == 0 && virtio_task_queue_take(OWNER, TRANSPORT, &done) == 0);

    /* Put in before the device may use its queue, a request waits for "go". */
    fresh(64);
    assert(begin() == 64 && submit(&second, 0) == 0 && !device.notified && !device.offered);
    assert(virtio_task_queue_go(OWNER, TRANSPORT) == 0 && device.notified == 1 && device.offered == 1);
}

/* What a task may not ask. Each is refused with nothing offered to the device, nothing
 * left pinned and no descriptor used up. */
static void test_refusals(void) {
    started(64);
    struct exo_queue_request request;
    #define REFUSED(...) do { __VA_ARGS__; assert(submit(&request, 0) == EXO_QUEUE_EINVAL && !pins_out && !device.offered); } while (0)
    REFUSED(request = one(NOT_HELD, 8, 0));                          /* memory it does not hold */
    REFUSED(request = one(NOT_HELD, 8, EXO_QUEUE_DEVICE_WRITES));
    REFUSED(request = one(0, 8, 0));
    REFUSED(request = one((uint64_t)(uintptr_t)kernel_frame, 8, EXO_QUEUE_DEVICE_WRITES)); /* the kernel's own frame */
    REFUSED(request = one((uint64_t)(uintptr_t)page_a, 8, EXO_QUEUE_DEVICE_WRITES)); /* a frame by where it is, not by where it is mapped */
    REFUSED(request = one(READ_ONLY, 8, EXO_QUEUE_DEVICE_WRITES));   /* a frame it may not write, for the device to write */
    REFUSED(request = one(A, 0, 0));                                 /* no bytes */
    REFUSED(request = one(A + 1, PAGE, 0));                          /* beyond its page */
    REFUSED(request = one(A + PAGE - 1, 2, 0));
    REFUSED(request = one(A, PAGE + 1, 0));
    REFUSED(request = one(A, UINT32_MAX, 0));
    REFUSED(request = one(A, 8, 4));                                 /* a flag there is not */
    REFUSED(request = one(A, 8, 0); request.buffer_count = 0);
    REFUSED(request = one(A, 8, 0); request.buffer_count = EXO_QUEUE_BUFFERS_MAX + 1);
    /* The same with four buffers that are all good, and what lies behind them in the
     * request reading as a fifth: only the count says there are too many. */
    REFUSED(request = one(A, 8, 0); request.buffer_count = EXO_QUEUE_BUFFERS_MAX + 1;
            for (unsigned i = 1; i < EXO_QUEUE_BUFFERS_MAX; i++) request.buffers[i] = (struct exo_queue_buffer){A, 8, 0};
            request.addresses[0] = (struct exo_queue_address){B, 8, 0});
    REFUSED(request = one(A, 8, 0); request.buffer_count = UINT32_MAX);
    /* An address, of a frame the task does hold, and no copied buffer to write it in. */
    REFUSED(request = one(A, 8, 0); request.address_count = 1;
            request.addresses[0] = (struct exo_queue_address){BACKING, 0, 0});
    /* What the device writes, and then something it reads. */
    REFUSED(request = one(A, 8, EXO_QUEUE_DEVICE_WRITES); request.buffer_count = 2;
            request.buffers[1] = (struct exo_queue_buffer){B, 8, 0});
    /* The second buffer is not the task's: the first is not left pinned. */
    REFUSED(request = one(A, 8, 0); request.buffer_count = 2;
            request.buffers[1] = (struct exo_queue_buffer){NOT_HELD, 8, EXO_QUEUE_DEVICE_WRITES});
    REFUSED(request = one(A, 8, 0); request.buffer_count = 4;
            request.buffers[1] = (struct exo_queue_buffer){B, 8, 0};
            request.buffers[2] = (struct exo_queue_buffer){A + 64, 8, EXO_QUEUE_DEVICE_WRITES};
            request.buffers[3] = (struct exo_queue_buffer){READ_ONLY, 8, EXO_QUEUE_DEVICE_WRITES});
    #undef REFUSED

    /* Copied buffers: only the first, only one the device reads, only so long, and its
     * bytes must have come with it. Addresses: inside the copy, of a page's start, of a
     * frame the task may write, with nothing in the field kept for later. */
    static const uint8_t bytes[EXO_QUEUE_COPY_MAX + 8];
    #define REFUSED(...) do { __VA_ARGS__; assert(submit(&request, bytes) == EXO_QUEUE_EINVAL && !pins_out && !device.offered); } while (0)
    REFUSED(request = one(A, 8, 0); request.buffer_count = 2;
            request.buffers[1] = (struct exo_queue_buffer){B, 8, EXO_QUEUE_COPIED});
    REFUSED(request = one(A, 8, EXO_QUEUE_COPIED | EXO_QUEUE_DEVICE_WRITES));
    REFUSED(request = one(A, EXO_QUEUE_COPY_MAX + 1, EXO_QUEUE_COPIED));
    REFUSED(request = one(A, 0, EXO_QUEUE_COPIED));                  /* a copy of no bytes */
    /* An input device is told no address inside a request: one that names a frame,
     * however good the frame, is refused. */
    REFUSED(request = one(A, 64, EXO_QUEUE_COPIED); request.address_count = 1;
            request.addresses[0] = (struct exo_queue_address){BACKING, 0, 0});
    #undef REFUSED
    struct exo_queue_request copied = one(A, 8, EXO_QUEUE_COPIED);
    assert(submit(&copied, 0) == EXO_QUEUE_EINVAL && !device.offered); /* no bytes came with it */

    /* A copied buffer without addresses is any device's to use. */
    struct exo_queue_request plain = one(A, 8, EXO_QUEUE_COPIED);
    assert(submit(&plain, bytes) == 0 && device.offered == 1 && pins_out == 0);
    /* After all that the queue is whole: a request goes in under the next number. */
    request = one(A, 8, 0);
    assert(submit(&request, 0) == 1 && device.offered == 2 && pins_out == 1);

    /* The form of an address, whatever the device: inside the copy to its last byte, and
     * nothing in the field kept for later. */
    #define FORMED(at, kept) (request = one(A, 64, EXO_QUEUE_COPIED), request.address_count = 1, \
            request.addresses[0] = (struct exo_queue_address){BACKING, at, kept}, well_formed(&request))
    assert(FORMED(0, 0) && FORMED(56, 0));
    assert(!FORMED(57, 0) && !FORMED(63, 0) && !FORMED(64, 0) && !FORMED(65, 0) && !FORMED(UINT32_MAX, 0));
    assert(!FORMED(0, 1) && !FORMED(0, UINT32_MAX));
    request.address_count = EXO_QUEUE_ADDRESSES_MAX;
    for (unsigned k = 0; k < EXO_QUEUE_ADDRESSES_MAX; k++) request.addresses[k] = (struct exo_queue_address){BACKING, 0, 0};
    request.addresses[0].reserved = 0;
    request.addresses[0].offset = 0;
    assert(well_formed(&request));
    request.address_count = EXO_QUEUE_ADDRESSES_MAX + 1;
    assert(!well_formed(&request));
    request.address_count = 2;
    request.addresses[1].offset = 60; /* the second one is looked at too */
    assert(!well_formed(&request));
    /* And no address without a copied buffer to write it in. */
    request = one(A, 64, 0);
    request.address_count = 1;
    request.addresses[0] = (struct exo_queue_address){BACKING, 0, 0};
    assert(!well_formed(&request));
    #undef FORMED
}

/* A display's "attach backing" command for `count` frames of the task's, the first at
 * `first`: the bytes as the task passes them, with a mark where each address goes, and
 * the request that has the kernel write the addresses. */
static uint8_t attach_bytes[EXO_QUEUE_COPY_MAX];
static struct exo_queue_request attach(uint32_t count, uint64_t first) {
    struct exo_queue_request request = one(A, GPU_ATTACH_ENTRIES_AT + count * GPU_ATTACH_ENTRY_BYTES, EXO_QUEUE_COPIED);
    memset(attach_bytes, 0, sizeof(attach_bytes));
    attach_bytes[0] = 0x06;
    attach_bytes[1] = 0x01;                       /* 0x0106, low byte first */
    attach_bytes[24] = 1;                         /* the picture's number */
    attach_bytes[GPU_ATTACH_COUNT_AT] = (uint8_t)count;
    request.buffer_count = 2;
    request.buffers[1] = (struct exo_queue_buffer){B, 24, EXO_QUEUE_DEVICE_WRITES};
    request.address_count = count;
    for (uint32_t i = 0; i < count && i < EXO_QUEUE_ADDRESSES_MAX; i++) {
        uint32_t entry = GPU_ATTACH_ENTRIES_AT + i * GPU_ATTACH_ENTRY_BYTES;
        memset(attach_bytes + entry, 0xDD, 8);    /* where the task may not say */
        attach_bytes[entry + 9] = 0x10;           /* a length of 4096 */
        request.addresses[i] = (struct exo_queue_address){first + i * PAGE, entry, 0};
    }
    return request;
}
static struct exo_queue_request command(uint32_t type, uint32_t length) {
    memset(attach_bytes, 0, sizeof(attach_bytes));
    attach_bytes[0] = (uint8_t)type;
    attach_bytes[1] = (uint8_t)(type >> 8);
    attach_bytes[2] = (uint8_t)(type >> 16);
    attach_bytes[3] = (uint8_t)(type >> 24);
    struct exo_queue_request request = one(A, length, EXO_QUEUE_COPIED);
    request.buffer_count = 2;
    request.buffers[1] = (struct exo_queue_buffer){B, 24, EXO_QUEUE_DEVICE_WRITES};
    return request;
}

/* A display: every command is copied, and the device reads the kernel's copy, which
 * nothing the task does afterwards changes. The one command that tells the device where
 * memory is carries the addresses the kernel wrote into it, of frames that stay pinned
 * until the device is reset. */
static void test_display(void) {
    device_kind = VIRTIO_DEVICE_GPU;
    started(64);
    struct exo_queue_request request = attach(2, BACKING);
    assert(submit(&request, attach_bytes) == 0 && device.last.count == 2 && pins_out == 3);
    const uint8_t *seen = (const uint8_t *)(uintptr_t)device.last.desc[0].addr;
    assert((uintptr_t)seen >= (uintptr_t)kernel_frame && (uintptr_t)seen + 64 <= (uintptr_t)kernel_frame + PAGE);
    assert(device.last.desc[0].len == 64 && device.last.desc[0].flags == DESC_NEXT);
    assert(device.last.desc[1].addr == (uintptr_t)page_b && device.last.desc[1].flags == DESC_WRITE);
    uint64_t first, second;
    memcpy(&first, seen + 32, 8);
    memcpy(&second, seen + 48, 8);
    assert(first == (uintptr_t)backing[0] && second == (uintptr_t)backing[1]);
    for (unsigned i = 0; i < 64; i++)
        if (i < 32 || (i >= 40 && i < 48) || i >= 56) assert(seen[i] == attach_bytes[i]);
    /* The task writes its own buffer and the bytes it passed; the device's are the same. */
    memset(attach_bytes, 0x77, sizeof(attach_bytes));
    memset(page_a, 0xEE, PAGE);
    assert(seen[0] == 0x06 && seen[1] == 0x01 && seen[41] == 0x10);
    assert(page_at(A)->pins == 0); /* the copied buffer's own frame was never the device's */

    /* A later command's addresses are of its own frames, not of those kept before it. */
    struct exo_queue_request later = attach(1, BACKING + 2 * PAGE);
    assert(submit(&later, attach_bytes) == 2 && pins_out == 5);
    memcpy(&first, (const uint8_t *)(uintptr_t)device.last.desc[0].addr + 32, 8);
    assert(first == (uintptr_t)backing[2]);
    device_returns_chain(2, 24);
    struct exo_queue_done done;
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && pins_out == 4); /* its frame is kept */

    /* Taken: the buffer the device wrote is released, the frames it was told of are not. */
    device_returns_chain(0, 24);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && pins_out == 3);
    assert(page_at(BACKING)->pins == 1 && page_at(BACKING + PAGE)->pins == 1 && page_at(B)->pins == 0);

    /* As many copies at once as there is room for, each in a place of its own. */
    uint64_t places[COPY_SLOTS];
    struct exo_queue_request flush = command(GPU_COMMAND_FLUSH, EXO_QUEUE_COPY_MAX);
    for (unsigned i = 0; i < COPY_SLOTS; i++) {
        memset(attach_bytes + 4, 0x10 + (int)i, sizeof(attach_bytes) - 4);
        assert(submit(&flush, attach_bytes) >= 0);
        places[i] = device.last.desc[0].addr;
        for (unsigned j = 0; j < i; j++) assert(places[j] + EXO_QUEUE_COPY_MAX <= places[i] || places[i] + EXO_QUEUE_COPY_MAX <= places[j]);
        assert(places[i] + EXO_QUEUE_COPY_MAX <= (uintptr_t)kernel_frame + PAGE);
    }
    for (unsigned i = 0; i < COPY_SLOTS; i++)
        for (unsigned j = 4; j < EXO_QUEUE_COPY_MAX; j++) assert(((const uint8_t *)(uintptr_t)places[i])[j] == 0x10 + i);
    assert(submit(&flush, attach_bytes) == EXO_QUEUE_EAGAIN);
    device_returns_chain(4, 24);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && done.request == 4);
    assert(submit(&flush, attach_bytes) == 4 && device.last.desc[0].addr == places[2]);

    /* The frames the device is told of are counted over all commands: no more than there
     * is room to keep, and a command that would go over keeps none. */
    started(64);
    struct exo_queue_request many = attach(EXO_QUEUE_ADDRESSES_MAX - 1, BACKING);
    assert(submit(&many, attach_bytes) == 0 && pins_out == EXO_QUEUE_ADDRESSES_MAX);
    many = attach(2, BACKING);
    assert(submit(&many, attach_bytes) == EXO_QUEUE_EAGAIN && pins_out == EXO_QUEUE_ADDRESSES_MAX);
    many = attach(1, BACKING + PAGE);
    assert(submit(&many, attach_bytes) == 2 && pins_out == EXO_QUEUE_ADDRESSES_MAX + 2);
    assert(submit(&many, attach_bytes) == EXO_QUEUE_EAGAIN);
    /* Ending the queue resets the device and releases them all. */
    assert(virtio_task_queue_end(OWNER, TRANSPORT) == 0 && pins_out == 0 && !kernel_frames);
    /* As many frames in one command as can be kept. */
    started(64);
    many = attach(EXO_QUEUE_ADDRESSES_MAX, BACKING);
    assert(submit(&many, attach_bytes) == 0 && pins_out == EXO_QUEUE_ADDRESSES_MAX + 1);
    device_kind = VIRTIO_DEVICE_INPUT;
}

/* What a task may not tell a display. Each is refused with nothing offered to the
 * device and nothing left pinned. */
static void test_display_refusals(void) {
    device_kind = VIRTIO_DEVICE_GPU;
    started(64);
    struct exo_queue_request request;
    #define REFUSED(...) do { __VA_ARGS__; assert(submit(&request, attach_bytes) == EXO_QUEUE_EINVAL && !pins_out && !device.offered); } while (0)
    /* The command in a buffer of the task's own, where the task writes what addresses
     * it likes and the kernel reads none of them. */
    REFUSED(request = attach(2, BACKING); request.buffers[0].flags = 0; request.address_count = 0);
    REFUSED(request = command(GPU_COMMAND_FLUSH, 48); request.buffers[0].flags = 0);
    /* The command's head copied and its entries in a second buffer the device reads. */
    REFUSED(request = attach(1, BACKING); request.buffer_count = 3;
            request.buffers[1] = (struct exo_queue_buffer){B, 16, 0};
            request.buffers[2] = (struct exo_queue_buffer){B + 64, 24, EXO_QUEUE_DEVICE_WRITES});
    REFUSED(request = command(GPU_COMMAND_SET_SCANOUT, 48); request.buffer_count = 3;
            request.buffers[1] = (struct exo_queue_buffer){B, 16, 0};
            request.buffers[2] = (struct exo_queue_buffer){B + 64, 24, EXO_QUEUE_DEVICE_WRITES});
    /* A command the kernel does not know: it may carry an address. */
    static const uint32_t unknown[] = {0, 1, 0x0100, 0x0102, 0x0107, 0x0108, 0x010C, 0x0200, 0x0300,
                                       0x01000106, 0x0106FFFF, 0xFFFFFFFF};
    for (unsigned i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++) REFUSED(request = command(unknown[i], 64));
    REFUSED(request = command(GPU_COMMAND_FLUSH, 23));      /* too short to say what it is */
    REFUSED(request = command(GPU_COMMAND_FLUSH, 1));
    /* A command that is not the one, told to carry an address all the same. */
    REFUSED(request = command(GPU_COMMAND_TRANSFER_2D, 56); request.address_count = 1;
            request.addresses[0] = (struct exo_queue_address){BACKING, 32, 0});
    /* The one that does: no entry; a count that is not the entries the kernel writes;
     * bytes after the last entry, or too few for it. */
    REFUSED(request = attach(1, BACKING); request.address_count = 0);
    REFUSED(request = attach(2, BACKING); attach_bytes[GPU_ATTACH_COUNT_AT] = 3);
    REFUSED(request = attach(2, BACKING); attach_bytes[GPU_ATTACH_COUNT_AT] = 1);
    REFUSED(request = attach(2, BACKING); attach_bytes[GPU_ATTACH_COUNT_AT + 1] = 1); /* 258 entries */
    REFUSED(request = attach(2, BACKING); request.buffers[0].length += 16);  /* a third entry, the task's own */
    REFUSED(request = attach(2, BACKING); request.buffers[0].length += 1);
    REFUSED(request = attach(2, BACKING); request.buffers[0].length -= 1);
    REFUSED(request = attach(2, BACKING); request.address_count = 1);        /* the second entry's address is the task's */
    /* An address written anywhere but at an entry: over a length, over the count, the
     * same entry twice. */
    REFUSED(request = attach(2, BACKING); request.addresses[1].offset = 40);
    REFUSED(request = attach(2, BACKING); request.addresses[0].offset = 24);
    REFUSED(request = attach(2, BACKING); request.addresses[1].offset = 32);
    REFUSED(request = attach(2, BACKING); request.addresses[0].offset = 48; request.addresses[1].offset = 32);
    /* An entry longer than the frame it names, or of no length. */
    REFUSED(request = attach(2, BACKING); attach_bytes[48 + 8] = 1);                 /* 4097 */
    REFUSED(request = attach(2, BACKING); attach_bytes[48 + 11] = 0x80);
    REFUSED(request = attach(1, BACKING); memset(attach_bytes + 40, 0xFF, 4));
    REFUSED(request = attach(1, BACKING); memset(attach_bytes + 40, 0, 4));
    /* A frame that is not the task's, that it may not write, or the middle of one; and
     * the first frame is not kept when the second is no good. */
    REFUSED(request = attach(1, NOT_HELD));
    REFUSED(request = attach(1, READ_ONLY));
    REFUSED(request = attach(1, BACKING + 8));
    REFUSED(request = attach(1, (uint64_t)(uintptr_t)backing[0]));
    REFUSED(request = attach(2, BACKING); request.addresses[1].vaddr = NOT_HELD);
    #undef REFUSED
    /* A length of one byte, and of exactly the frame, are within it. */
    request = attach(2, BACKING);
    attach_bytes[32 + 8] = 1;
    attach_bytes[32 + 9] = 0;
    assert(submit(&request, attach_bytes) == 0 && pins_out == 3 && device.offered == 1);
    struct exo_queue_done done;
    device_returns_chain(0, 24);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1);
    /* Each of the other commands the kernel lets through, from its shortest form on. */
    static const uint32_t known[] = {GPU_COMMAND_CREATE_2D, GPU_COMMAND_SET_SCANOUT, GPU_COMMAND_FLUSH, GPU_COMMAND_TRANSFER_2D};
    for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        request = command(known[i], 24 + 8 * i);
        assert(submit(&request, attach_bytes) >= 0);
    }
    assert(device.offered == 5);
    device_kind = VIRTIO_DEVICE_INPUT;
}

/* A full queue, and what comes back making room; for each size of queue. */
static void test_queue_fills(uint32_t queue_max) {
    started(queue_max);
    struct exo_queue_request request = one(A, 8, EXO_QUEUE_DEVICE_WRITES);
    struct exo_queue_done done;
    for (uint32_t i = 0; i < queue_max; i++) assert(submit(&request, 0) == (int)i);
    assert(submit(&request, 0) == EXO_QUEUE_EAGAIN && pins_out == queue_max && device.offered == queue_max);
    /* Far more requests than the queue has descriptors, and than its 16-bit indices
     * count: each number comes back and is used again. */
    for (unsigned i = 0; i < 70000; i++) {
        uint32_t number = (i * 7 + 3) % queue_max;
        device_returns_chain(number, i);
        assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && done.request == number && done.written == i);
        assert(submit(&request, 0) == (int)number && submit(&request, 0) == EXO_QUEUE_EAGAIN);
    }
    assert(pins_out == queue_max && page_at(A)->pins == queue_max);

    /* A request of several buffers needs that many descriptors, and gets none if there
     * are too few. */
    if (queue_max >= 4) {
        struct exo_queue_request wide = {.buffer_count = 4};
        for (unsigned i = 0; i < 4; i++) wide.buffers[i] = (struct exo_queue_buffer){B + 8 * i, 8, EXO_QUEUE_DEVICE_WRITES};
        for (unsigned i = 0; i < 3; i++) {
            device_returns_chain(i, 0);
            assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1);
        }
        assert(submit(&wide, 0) == EXO_QUEUE_EAGAIN && page_at(B)->pins == 0);
        device_returns_chain(3, 0);
        assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1);
        assert(submit(&wide, 0) == 0 && device.last.count == 4 && page_at(B)->pins == 4);
        for (unsigned i = 0; i < 4; i++) assert(device.last.desc[i].addr == (uintptr_t)page_b + 8 * i);
    }
}

/* What the device hands back is its word: a number that is no request's with it ends
 * the queue for its driver, and releases nothing. */
static void test_device_misbehaves(void) {
    struct exo_queue_request request = one(A, 8, EXO_QUEUE_DEVICE_WRITES);
    struct exo_queue_done done = {77, 77};
    started(64);
    assert(submit(&request, 0) == 0);
    device_returns_chain(1, 8);          /* a request that was never put in */
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EIO && done.request == 77 && pins_out == 1);
    device_returns_chain(64, 8);         /* beyond the queue */
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EIO && pins_out == 1);
    device_returns_chain(0xFFFFFFFF, 8);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EIO && pins_out == 1);
    device_returns_chain(0, 8);
    device_returns_chain(0, 8);          /* the same request twice */
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == 1 && pins_out == 0);
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EIO);
    started(16);
    device_returns_chain(16, 0);         /* beyond a smaller queue */
    assert(virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EIO);
}

/* Ending, and a task that is gone: the device is reset first, and only then is what it
 * held let go. A device that does not reset keeps everything, and is nobody's again. */
static void test_end(void) {
    struct exo_queue_request request = one(A, 8, EXO_QUEUE_DEVICE_WRITES);
    struct exo_queue_done done;
    started(64);
    assert(submit(&request, 0) == 0 && submit(&request, 0) == 1 && pins_out == 2);
    unsigned resets = device.resets;
    assert(virtio_task_queue_end(OWNER, TRANSPORT) == 0);
    assert(device.resets == resets + 1 && device.status == 0 && pins_out == 0 && !kernel_frames);
    assert(virtio_task_queue_end(OWNER, TRANSPORT) == EXO_QUEUE_EINVAL);
    assert(submit(&request, 0) == EXO_QUEUE_EINVAL && virtio_task_queue_take(OWNER, TRANSPORT, &done) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_go(OWNER, TRANSPORT) == EXO_QUEUE_EINVAL);
    /* The device is free for another task now. */
    assert(virtio_task_queue_begin(OTHER, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == 64);
    assert(virtio_task_queue_end(OTHER, TRANSPORT) == 0);

    /* The task is gone: the same, without its asking. */
    started(64);
    assert(submit(&request, 0) == 0 && pins_out == 1);
    resets = device.resets;
    virtio_task_queue_task_exit(OWNER);
    assert(device.resets == resets + 1 && pins_out == 0 && !kernel_frames);
    virtio_task_queue_task_exit(OWNER);
    virtio_task_queue_task_exit(0);
    assert(device.resets == resets + 1);

    /* A device that does not reset: its memory stays pinned and the kernel's frame its
     * own, the kernel says so once, and nobody can begin it again. */
    started(64);
    assert(submit(&request, 0) == 0 && pins_out == 1);
    device.reset_hangs = true;
    said = 0;
    resets = device.resets;
    assert(virtio_task_queue_end(OWNER, TRANSPORT) == EXO_QUEUE_EIO && pins_out == 1 && kernel_frames == 1 && said == 1);
    assert(begin() == EXO_QUEUE_EINVAL && virtio_task_queue_begin(OTHER, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    assert(submit(&request, 0) == EXO_QUEUE_EINVAL && pins_out == 1);
    assert(virtio_task_queue_submit(0, SPACE, TRANSPORT, &request, 0) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_end(0, TRANSPORT) == EXO_QUEUE_EINVAL);
    assert(virtio_task_queue_begin(0, TRANSPORT, VIRTIO_DEVICE_INPUT, 0) == EXO_QUEUE_EINVAL);
    virtio_task_queue_task_exit(OWNER);
    virtio_task_queue_task_exit(0);
    /* And nothing more is asked of the device: not even another reset. */
    assert(pins_out == 1 && kernel_frames == 1 && said == 1 && device.resets == resets + 1);
    started(64);
    assert(submit(&request, 0) == 0);
    device.reset_hangs = true;
    virtio_task_queue_task_exit(OWNER);
    assert(pins_out == 1 && kernel_frames == 1);

    /* A frame that cannot be released is said, and the rest is still released. */
    started(64);
    assert(submit(&request, 0) == 0);
    unpin_fails = true;
    said = 0;
    assert(virtio_task_queue_end(OWNER, TRANSPORT) == 0 && said >= 1 && !kernel_frames);
}

int main(void) {
    test_begin();
    test_config();
    test_requests();
    test_refusals();
    test_display();
    test_display_refusals();
    test_queue_fills(64);
    test_queue_fills(16);
    test_queue_fills(1);
    test_device_misbehaves();
    test_end();
    puts("virtio task queue tests passed");
    return 0;
}
