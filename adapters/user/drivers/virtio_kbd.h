#ifndef _ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_
#define _ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_

#include "console_ring.h"
#include "keymap.h"
#include "virtio_queue.h"

/* A virtio keyboard (VIRTIO 1.2, 5.8, the input device): what its driver does with the
 * device, apart from being a task. The device reports each key going down and coming up
 * as an event of eight bytes, written into a buffer the driver offered on the event
 * queue. Every descriptor of that queue is one such buffer, offered when the device is
 * started and again each time it comes back. */

enum { VIRTIO_INPUT_EVENT_QUEUE = 0 };
/* The device's own registers: a question in two bytes, then the answer's length and the
 * answer. "Which events of this type can you send?" is answered with a bitmap. */
enum { INPUT_CONFIG_SELECT = REG_CONFIG, INPUT_CONFIG_SUBSEL = REG_CONFIG + 1,
       INPUT_CONFIG_SIZE = REG_CONFIG + 2, INPUT_CONFIG_BITMAP = REG_CONFIG + 8 };
#define INPUT_CONFIG_EVENT_BITS 0x11U
/* Event types and key codes are Linux's (include/uapi/linux/input-event-codes.h). */
#define INPUT_EVENT_KEY 1U
#define INPUT_KEY_ENTER 28U

struct virtio_input_event { uint16_t type, code; uint32_t value; };
_Static_assert(VIRTIO_QUEUE_SIZE * sizeof(struct virtio_input_event) <= VIRTIO_QUEUE_BUFFER_BYTES,
               "a buffer for every descriptor");
VIRTIO_BUFFER_ALIGNED(struct virtio_input_event, 0); /* an array of them from the start */

struct virtio_kbd {
    struct virtio_queue events;
    bool left_shift, right_shift;
};

enum virtio_kbd_result {
    VIRTIO_KBD_NOTHING, /* no character was added to the ring */
    VIRTIO_KBD_TYPED,   /* at least one was */
    VIRTIO_KBD_BROKEN,  /* the device handed back a buffer that is not one of the queue's */
};

#ifdef VIRTIO_UNIT_TEST
uint8_t virtio_test_config_read(volatile uint32_t *registers, uint32_t offset);
void virtio_test_config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value);
#define config_read virtio_test_config_read
#define config_write virtio_test_config_write
#else
/* The input device's own registers are single bytes. */
static inline uint8_t config_read(volatile uint32_t *registers, uint32_t offset) {
    return ((volatile uint8_t *)registers)[offset];
}
static inline void config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value) {
    ((volatile uint8_t *)registers)[offset] = value;
}
#endif

/* Is the input device a keyboard? A mouse and a tablet are input devices with keys too
 * (their buttons); what none of them has is Enter. */
static inline bool virtio_kbd_has_enter(volatile uint32_t *registers) {
    config_write(registers, INPUT_CONFIG_SELECT, INPUT_CONFIG_EVENT_BITS);
    config_write(registers, INPUT_CONFIG_SUBSEL, INPUT_EVENT_KEY);
    return config_read(registers, INPUT_CONFIG_SIZE) > INPUT_KEY_ENTER / 8 &&
           (config_read(registers, INPUT_CONFIG_BITMAP + INPUT_KEY_ENTER / 8) &
            (1U << (INPUT_KEY_ENTER % 8)));
}

/* Start the keyboard behind `registers` with `frame` for its event queue. False if the
 * device is not a keyboard this driver can drive; it is then left reset or marked failed. */
static inline bool virtio_kbd_start(struct virtio_kbd *kbd, volatile uint32_t *registers,
                                    struct virtio_queue_frame *frame, uint64_t frame_phys) {
    kbd->left_shift = kbd->right_shift = false;
    if (!virtio_device_begin(registers, VIRTIO_DEVICE_INPUT)) return false;
    if (!virtio_kbd_has_enter(registers) ||
        !virtio_queue_setup(&kbd->events, registers, VIRTIO_INPUT_EVENT_QUEUE, frame, frame_phys)) {
        virtio_device_fail(registers);
        return false;
    }
    for (uint16_t i = 0; i < kbd->events.size; i++) {
        frame->desc[i] = (struct virtq_desc){
            frame_phys + offsetof(struct virtio_queue_frame, buffers) + i * sizeof(struct virtio_input_event),
            sizeof(struct virtio_input_event), DESC_WRITE, 0};
        virtio_queue_offer(&kbd->events, i);
    }
    virtio_device_go(registers);
    virtio_queue_notify(&kbd->events);
    return true;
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
    struct virtq_used_elem done;
    bool typed = false, returned = false;
    virtio_acknowledge_interrupt(kbd->events.registers);
    while (virtio_queue_take(&kbd->events, &done)) {
        if (done.id >= kbd->events.size) return VIRTIO_KBD_BROKEN;
        /* The buffer is memory the device can still write: each field is read once. */
        const volatile struct virtio_input_event *events = virtio_queue_buffer(kbd->events.frame, 0);
        const volatile struct virtio_input_event *event = events + done.id;
        if (done.len >= sizeof(*event) &&
            virtio_kbd_event(kbd, event->type, event->code, event->value, ring)) typed = true;
        virtio_queue_offer(&kbd->events, (uint16_t)done.id);
        returned = true;
    }
    if (returned) virtio_queue_notify(&kbd->events);
    return typed ? VIRTIO_KBD_TYPED : VIRTIO_KBD_NOTHING;
}

#endif /* !_ADAPTERS_USER_DRIVERS_VIRTIO_KBD_H_ */
