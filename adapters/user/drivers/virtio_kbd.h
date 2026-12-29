#ifndef _ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_
#define _ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_

#include "console_ring.h"
#include "keymap.h"
#include "device_queue.h"
#include "virtio/virtio_mmio.h"
#ifndef VIRTIO_UNIT_TEST
#include "user/sdk/exo_user.h" /* the calls on the device's queue; a host test brings its own */
#endif

/* A virtio keyboard (VIRTIO 1.2, 5.8, the input device): what its driver does with the
 * device, apart from being a task. The device reports each key going down and coming up
 * as an event of eight bytes, written into a buffer the driver offered on the event
 * queue.
 *
 * The device's registers and its queue are the kernel's (ports/outbound/device_queue.h):
 * the driver holds the capability for the queue and asks the kernel for each step. Its
 * buffers are its own memory, one frame, a buffer for every request the queue takes;
 * each is offered when the device is started and again each time it comes back. */

enum { VIRTIO_INPUT_EVENT_QUEUE = 0 };
/* The device's own registers, by their place among them: a question in two bytes, then
 * the answer's length and the answer. "Which events of this type can you send?" is
 * answered with a bitmap. */
enum { INPUT_CONFIG_SELECT = 0, INPUT_CONFIG_SUBSEL = 1, INPUT_CONFIG_SIZE = 2, INPUT_CONFIG_BITMAP = 8 };
#define INPUT_CONFIG_EVENT_BITS 0x11U
/* Event types and key codes are Linux's (include/uapi/linux/input-event-codes.h). */
#define INPUT_EVENT_KEY 1U
#define INPUT_KEY_ENTER 28U

#define VIRTIO_KBD_BUFFERS 64U /* as many as the largest queue takes */
struct virtio_input_event { uint16_t type, code; uint32_t value; };
_Static_assert(VIRTIO_KBD_BUFFERS * sizeof(struct virtio_input_event) <= 4096, "the buffers are one frame");

struct virtio_kbd {
    cap_id_t queue;                             /* the capability for the device's queue */
    volatile struct virtio_input_event *events; /* the buffers: memory the device writes */
    uint32_t size;                              /* how many of them the queue takes */
    uint8_t buffer_of[VIRTIO_KBD_BUFFERS];      /* which buffer the request of each number is */
    bool left_shift, right_shift;
};

enum virtio_kbd_result {
    VIRTIO_KBD_NOTHING, /* no character was added to the ring */
    VIRTIO_KBD_TYPED,   /* at least one was */
    VIRTIO_KBD_BROKEN,  /* the device handed back what it was never given, or its queue is gone */
};

/* Is the input device a keyboard? A mouse and a tablet are input devices with keys too
 * (their buttons); what none of them has is Enter. */
static inline bool virtio_kbd_has_enter(cap_id_t queue) {
    if (sys_queue_config_write(queue, INPUT_CONFIG_SELECT, INPUT_CONFIG_EVENT_BITS) != 0 ||
        sys_queue_config_write(queue, INPUT_CONFIG_SUBSEL, INPUT_EVENT_KEY) != 0) return false;
    int64_t size = sys_queue_config_read(queue, INPUT_CONFIG_SIZE);
    int64_t keys = sys_queue_config_read(queue, INPUT_CONFIG_BITMAP + INPUT_KEY_ENTER / 8);
    return size > INPUT_KEY_ENTER / 8 && keys >= 0 && (keys & (1 << (INPUT_KEY_ENTER % 8)));
}

/* Offer the device buffer `index` for its next event, and note under which number. */
static inline bool virtio_kbd_offer(struct virtio_kbd *kbd, uint32_t index) {
    struct exo_queue_request request;
    request.buffer_count = 1;
    request.address_count = 0;
    request.buffers[0].vaddr = (uint64_t)(uintptr_t)&kbd->events[index];
    request.buffers[0].length = sizeof(struct virtio_input_event);
    request.buffers[0].flags = EXO_QUEUE_DEVICE_WRITES;
    int64_t number = sys_queue_submit(kbd->queue, &request);
    if (number < 0 || number >= VIRTIO_KBD_BUFFERS) return false;
    kbd->buffer_of[number] = (uint8_t)index;
    return true;
}

/* Start the keyboard behind the queue `queue` names, with `events` for its buffers. False
 * if the device is not a keyboard this driver can drive; it is then left reset. */
static inline bool virtio_kbd_start(struct virtio_kbd *kbd, cap_id_t queue,
                                    volatile struct virtio_input_event *events) {
    kbd->queue = queue;
    kbd->events = events;
    kbd->left_shift = kbd->right_shift = false;
    int64_t size = sys_queue_begin(queue, VIRTIO_DEVICE_INPUT, VIRTIO_INPUT_EVENT_QUEUE);
    if (size <= 0) return false;
    kbd->size = size < VIRTIO_KBD_BUFFERS ? (uint32_t)size : VIRTIO_KBD_BUFFERS;
    bool started = virtio_kbd_has_enter(queue);
    for (uint32_t i = 0; started && i < kbd->size; i++) started = virtio_kbd_offer(kbd, i);
    if (started && sys_queue_go(queue) == 0) return true;
    sys_queue_end(queue);
    return false;
}

/* One event. True if it typed a character that went into the ring. */
static inline bool virtio_kbd_event(struct virtio_kbd *kbd, uint16_t type, uint16_t code,
                                    uint32_t value, struct console_ring *ring) {
    if (type != INPUT_EVENT_KEY) return false; /* the end of a report, or a light */
    if (code == KEYMAP_LEFT_SHIFT)  { kbd->left_shift = value != 0;  return false; }
    if (code == KEYMAP_RIGHT_SHIFT) { kbd->right_shift = value != 0; return false; }
    if (!value) return false;                  /* a key coming up */
    char ch = keymap_char(code, kbd->left_shift || kbd->right_shift);
    return ch && console_ring_put(ring, ch);
}

/* The device interrupted: take every event it has handed back, put what was typed into
 * `ring`, and offer each buffer again. */
static inline enum virtio_kbd_result virtio_kbd_serve(struct virtio_kbd *kbd,
                                                      struct console_ring *ring) {
    struct exo_queue_done done;
    bool typed = false;
    for (;;) {
        int64_t taken = sys_queue_take(kbd->queue, &done);
        if (taken == 0) return typed ? VIRTIO_KBD_TYPED : VIRTIO_KBD_NOTHING;
        if (taken != 1 || done.request >= VIRTIO_KBD_BUFFERS) return VIRTIO_KBD_BROKEN;
        uint32_t index = kbd->buffer_of[done.request];
        /* The buffer is memory the device can still write: each field is read once. */
        const volatile struct virtio_input_event *event = &kbd->events[index];
        if (done.written >= sizeof(*event) &&
            virtio_kbd_event(kbd, event->type, event->code, event->value, ring)) typed = true;
        if (!virtio_kbd_offer(kbd, index)) return VIRTIO_KBD_BROKEN;
    }
}

#endif /* !_ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_ */
