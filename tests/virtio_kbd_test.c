/* Host test of the virtio keyboard driver's device logic, on top of the kernel's side of
 * the device's queue (adapters/virtio/virtio_task_queue.c), against a model of the device:
 * the memory-mapped transport's registers, the input device's own, and its event queue.
 * The driver's calls on the queue are answered by the kernel's code itself, so what the
 * model sees is what a real device would: it checks each step of the handshake and every
 * buffer it is offered, types keys by Linux's own key codes, and can be told to
 * misbehave. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input-event-codes.h>

#include "virtio_task_queue_under_driver.h"

/* The task: its one frame for the device's events, at the address it is mapped at, and
 * how many of its buffers are pinned. A test can have the kernel refuse to pin. */
static uint8_t *events_frame;
static unsigned pins_out;
static bool pin_refused;
cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t vaddr, size_t length,
                               bool device_writes, uint64_t *phys_addr) {
    uintptr_t start = (uintptr_t)vaddr, frame = (uintptr_t)events_frame;
    assert(owner == OWNER && space == SPACE && device_writes);
    if (pin_refused || start < frame || !length || start + length > frame + 4096) return EXO_INVALID_CAP;
    pins_out++;
    *phys_addr = vaddr;
    return 1;
}
bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count) {
    (void)segments;
    assert(pins_out >= *count);
    pins_out -= (unsigned)*count;
    *count = 0;
    return true;
}

#include "../adapters/user/drivers/virtio_kbd.h"

/* The device. */
static struct virtio_device {
    VIRTIO_TRANSPORT_FIELDS
    bool is_tablet;                                         /* keys, and Enter not among them */
    bool has_no_keys;                                       /* asked for its keys, it answers nothing */
    bool lacks_enter;                                       /* every key but Enter */
    bool only_enter;                                        /* Enter and no other key */
    uint8_t select, subsel;
    uint16_t seen;                                          /* how far it has read the avail ring */
    uint16_t held[VIRTIO_KBD_BUFFERS];                      /* buffers offered to it, oldest first */
    unsigned held_count;
    unsigned dropped;
    bool newest_first;   /* it writes an event into the buffer it was offered last */
    enum { ANSWERS, WRONG_ID, SHORT_EVENT } behavior;
} device;
#define VIRTIO_MODEL_QUEUE VIRTIO_INPUT_EVENT_QUEUE

static void device_forgets(void) {
    device.seen = 0;
    device.held_count = 0;
}

/* The driver said the queue has something new: the device takes the buffers. */
static void device_takes_queue(void) {
    const uint16_t *avail = device_avail();
    const struct virtq_desc *desc = device_desc();
    while (device.seen != avail[1]) {
        uint16_t head = avail[2 + device.seen++ % device.queue_num];
        /* One buffer for one event, the device's to write, inside the task's frame for
         * them and no other buffer's. Never more buffers than the queue has descriptors:
         * a buffer offered twice would show here. */
        uintptr_t start = (uintptr_t)events_frame, end = start + 4096;
        assert(head < device.queue_num && device.held_count < device.queue_num);
        assert(desc[head].len == 8 && desc[head].flags == DESC_WRITE);
        assert(desc[head].addr >= start && desc[head].addr + 8 <= end && desc[head].addr % 8 == 0);
        for (unsigned i = 0; i < device.held_count; i++)
            assert(device.held[i] != head && desc[device.held[i]].addr != desc[head].addr);
        device.held[device.held_count++] = head;
    }
}

/* The device reports one event, in the oldest buffer it holds unless told otherwise: it
 * may use them in any order. Without a buffer the event is lost, as on the real device. */
static void device_event(uint16_t type, uint16_t code, uint32_t value) {
    if (!device.held_count) {
        device.dropped++;
        return;
    }
    const struct virtq_desc *desc = device_desc();
    unsigned position = device.newest_first ? device.held_count - 1 : 0;
    uint16_t head = device.held[position];
    memmove(&device.held[position], &device.held[position + 1],
            (--device.held_count - position) * sizeof(device.held[0]));

    struct virtio_input_event event = {type, code, value};
    memcpy((void *)(uintptr_t)desc[head].addr, &event, sizeof(event));
    device_returns_chain(device.behavior == WRONG_ID ? head + VIRTIO_KBD_BUFFERS : head,
                         device.behavior == SHORT_EVENT ? 4 : 8);
}

/* A key goes down or comes up: the event and the mark that ends a report. */
static void device_key(uint16_t code, uint32_t value) {
    device_event(EV_KEY, code, value);
    device_event(EV_SYN, SYN_REPORT, 0);
}

#define VIRTIO_TRANSPORT_MODEL_BODY
#include "virtio_transport_model.h"

/* The input device's own registers: asked which keys it has, it answers with a bitmap
 * (a keyboard's has Enter; a tablet's has only its buttons). They are the driver's to
 * use once the features are agreed. */
uint8_t virtio_test_config_read(volatile uint32_t *registers, uint32_t offset) {
    assert(registers == &registers_stand_in && (device.status & STATUS_FEATURES_OK));
    bool asked_for_keys = device.select == 0x11 && device.subsel == EV_KEY;
    unsigned size = !asked_for_keys || device.has_no_keys ? 0 : device.is_tablet ? 36 : 16;
    offset -= REG_CONFIG; /* the driver names its device's own registers from their start */
    if (offset == INPUT_CONFIG_SIZE) return (uint8_t)size;
    assert(offset >= INPUT_CONFIG_BITMAP && offset < INPUT_CONFIG_BITMAP + 128);
    unsigned byte = offset - INPUT_CONFIG_BITMAP;
    if (byte >= size) return 0xFF; /* beyond the answer: whatever was left there */
    if (device.is_tablet) return byte == BTN_LEFT / 8 ? 1U << (BTN_LEFT % 8) : 0;
    uint8_t enter = byte == KEY_ENTER / 8 ? 1U << (KEY_ENTER % 8) : 0;
    if (device.only_enter) return enter;
    return 0xFF & ~(device.lacks_enter ? enter : 0); /* every key up to 127 */
}

void virtio_test_config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value) {
    assert(registers == &registers_stand_in && (device.status & STATUS_FEATURES_OK));
    if (offset == REG_CONFIG + INPUT_CONFIG_SELECT) device.select = value;
    else if (offset == REG_CONFIG + INPUT_CONFIG_SUBSEL) device.subsel = value;
    else abort();
}

/* A fresh keyboard whose queue takes up to `queue_max` descriptors, a kernel that drives
 * nothing yet, and the task's frame for events full of anything but zeroes. */
static void fresh_device(uint32_t queue_max) {
    kernel_forgets();
    pins_out = 0;
    pin_refused = false;
    memset(&device, 0, sizeof(device));
    device.version = VIRTIO_VERSION;
    device.device_id = VIRTIO_DEVICE_INPUT;
    device.features[0] = 0xFFFFFFFF;
    device.features[1] = VIRTIO_F_VERSION_1 | 1U << 1;
    device.queue_max = queue_max;
    memset(events_frame, 0xA5, 4096);
}

static bool start(struct virtio_kbd *kbd) {
    return virtio_kbd_start(kbd, QUEUE_CAP, (volatile struct virtio_input_event *)(void *)events_frame);
}

static struct console_ring ring;

/* What has been typed into the ring, as a string. */
static const char *typed(void) {
    static char text[CONSOLE_RING_SIZE + 1];
    size_t length = 0;
    while (console_ring_take(&ring, &text[length])) length++;
    text[length] = 0;
    return text;
}

static void test_start(void) {
    struct virtio_kbd kbd;
    const uint32_t all = STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK;

    /* The device takes the driver. Of all it offers only "VIRTIO 1" is accepted, and
     * every descriptor of the queue is a buffer the device already holds. */
    fresh_device(64);
    memset(&kbd, 0xFF, sizeof(kbd)); /* whatever was on the task's stack */
    assert(start(&kbd) && device.resets == 1 && device.status == all);
    assert(device.accepted[0] == 0 && device.accepted[1] == VIRTIO_F_VERSION_1);
    assert(device.queue_num == 64 && kbd.size == 64 && device.held_count == 64 && pins_out == 64);
    assert(!kbd.left_shift && !kbd.right_shift);
    /* The queue is the kernel's: no part of it is in the task's memory. */
    assert(device.desc == (uintptr_t)kernel_frame && device.avail - device.desc < 4096 && device.used - device.desc < 4096);

    /* The largest queue the device takes, up to the driver's buffers: a power of two. */
    fresh_device(1024);
    assert(start(&kbd) && device.queue_num == VIRTIO_KBD_BUFFERS && device.held_count == VIRTIO_KBD_BUFFERS);
    fresh_device(40);
    assert(start(&kbd) && device.queue_num == 32 && device.held_count == 32);
    fresh_device(1);
    assert(start(&kbd) && device.queue_num == 1 && device.held_count == 1);

    /* Not an input device, or one behind the legacy transport: left as it was found. */
    fresh_device(64);
    device.device_id = VIRTIO_DEVICE_BLOCK;
    assert(!start(&kbd) && device.resets == 0 && device.status == 0);
    fresh_device(64);
    device.version = 1;
    assert(!start(&kbd) && device.resets == 0 && device.status == 0);

    /* Each way the handshake can fail tells the device so and starts nothing. */
    fresh_device(64);
    device.features[1] = 0;                                  /* not a VIRTIO 1 device */
    assert(!start(&kbd) && (device.status & STATUS_FAILED) && !(device.status & STATUS_DRIVER_OK));
    fresh_device(64);
    device.refuses_features = true;
    assert(!start(&kbd) && (device.status & STATUS_FAILED) && !(device.status & STATUS_DRIVER_OK));
    /* An input device that is no keyboard is given back as it should be left: reset,
     * with nothing of the task's pinned and the kernel's frame returned. */
    fresh_device(64);
    device.is_tablet = true;                                 /* an input device without Enter */
    assert(!start(&kbd) && device.status == 0 && !device.queue_ready && device.resets == 2);
    assert(!pins_out && !kernel_frame && !device.held_count);
    fresh_device(64);
    device.has_no_keys = true;                               /* its answer is empty */
    assert(!start(&kbd) && device.status == 0 && !device.queue_ready && device.resets == 2 && !kernel_frame);
    /* What makes a keyboard is the Enter key and no other: every key but that one is
     * none, and that one alone is one. */
    fresh_device(64);
    device.lacks_enter = true;
    assert(!start(&kbd) && device.status == 0 && device.resets == 2);
    fresh_device(64);
    device.only_enter = true;
    assert(start(&kbd) && device.held_count == 64);
    /* The same if the kernel will not take a buffer: nothing is left half offered. */
    fresh_device(64);
    pin_refused = true;
    assert(!start(&kbd) && device.status == 0 && device.resets == 2 && !pins_out && !kernel_frame);
    fresh_device(0);                                         /* it has no such queue */
    assert(!start(&kbd) && (device.status & STATUS_FAILED) && !device.queue_ready);
    fresh_device(64);
    device.queue_stays_ready = true;                         /* its queue is still someone's */
    assert(!start(&kbd) && (device.status & STATUS_FAILED) && !device.queue_num);
    fresh_device(64);
    device.queue_ready = 1;                                  /* a queue someone left in use */
    device.reset_hangs = true;
    device.status = STATUS_DRIVER_OK;
    /* A device that does not come out of its reset is not driven; the wait is the
     * kernel's, and ends by its clock. */
    uint64_t before = clock_readings;
    assert(!start(&kbd) && device.status == STATUS_DRIVER_OK && device.resets == 1);
    assert(clock_readings - before > VIRTIO_TASK_QUEUE_RESET_US && clock_readings - before < 4 * VIRTIO_TASK_QUEUE_RESET_US);
}

static void test_typing(void) {
    struct virtio_kbd kbd;
    memset(&ring, 0, sizeof(ring));
    fresh_device(64);
    assert(start(&kbd));

    /* Nothing has happened: nothing is typed. */
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_NOTHING && !*typed());

    /* A key down types its character; the key coming up types nothing. */
    device_key(KEY_A, 1);
    assert(device.interrupt && virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED && !device.interrupt);
    assert(strcmp(typed(), "a") == 0);
    device_key(KEY_A, 0);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_NOTHING && !*typed());
    /* Every buffer is with the device again. */
    assert(device.held_count == 64);

    /* Several keys between two looks, and a key held down long enough to repeat. */
    const uint16_t word[] = {KEY_H, KEY_E, KEY_L, KEY_L, KEY_O, KEY_SPACE, KEY_1, KEY_DOT, KEY_ENTER};
    for (size_t i = 0; i < sizeof(word) / sizeof(word[0]); i++) {
        device_key(word[i], 1);
        device_key(word[i], 0);
    }
    device_key(KEY_X, 1);
    device_key(KEY_X, 2);
    device_key(KEY_X, 0);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED && strcmp(typed(), "hello 1.\nxx") == 0);

    /* Shift, either one, for as long as it is held. */
    device_key(KEY_LEFTSHIFT, 1);
    device_key(KEY_A, 1);
    device_key(KEY_MINUS, 1);
    device_key(KEY_RIGHTSHIFT, 1);
    device_key(KEY_LEFTSHIFT, 0);
    device_key(KEY_SLASH, 1);       /* the right one is still down */
    device_key(KEY_RIGHTSHIFT, 0);
    device_key(KEY_SLASH, 1);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED && strcmp(typed(), "A_?/") == 0);
    assert(!kbd.left_shift && !kbd.right_shift);

    /* Keys that type nothing, a code beyond the map, and events that are not keys. */
    device_key(KEY_LEFTCTRL, 1);
    device_key(KEY_F1, 1);
    device_key(KEY_UP, 1);
    device_key(KEY_MAX, 1);
    device_event(EV_KEY, 0xFFFF, 1);
    device_event(EV_MSC, KEY_A, 1);
    device_event(EV_LED, KEY_B, 1);
    device_event(EV_SYN, KEY_C, 1);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_NOTHING && !*typed() && device.held_count == 64);

    /* An event the device says it wrote only half of is not read. */
    device.behavior = SHORT_EVENT;
    device_event(EV_KEY, KEY_Q, 1);
    device.behavior = ANSWERS;
    device_key(KEY_W, 1);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED && strcmp(typed(), "w") == 0);
    assert(device.held_count == 64);
}

/* The whole map against Linux's own key codes, which are what the device sends. */
static void test_keymap(void) {
    static const struct { uint16_t key; char plain, shifted; } keys[] = {
        {KEY_ESC, 27, 27}, {KEY_1, '1', '!'}, {KEY_2, '2', '@'}, {KEY_3, '3', '#'}, {KEY_4, '4', '$'},
        {KEY_5, '5', '%'}, {KEY_6, '6', '^'}, {KEY_7, '7', '&'}, {KEY_8, '8', '*'}, {KEY_9, '9', '('},
        {KEY_0, '0', ')'}, {KEY_MINUS, '-', '_'}, {KEY_EQUAL, '=', '+'}, {KEY_BACKSPACE, '\b', '\b'},
        {KEY_TAB, '\t', '\t'}, {KEY_Q, 'q', 'Q'}, {KEY_W, 'w', 'W'}, {KEY_E, 'e', 'E'}, {KEY_R, 'r', 'R'},
        {KEY_T, 't', 'T'}, {KEY_Y, 'y', 'Y'}, {KEY_U, 'u', 'U'}, {KEY_I, 'i', 'I'}, {KEY_O, 'o', 'O'},
        {KEY_P, 'p', 'P'}, {KEY_LEFTBRACE, '[', '{'}, {KEY_RIGHTBRACE, ']', '}'}, {KEY_ENTER, '\n', '\n'},
        {KEY_A, 'a', 'A'}, {KEY_S, 's', 'S'}, {KEY_D, 'd', 'D'}, {KEY_F, 'f', 'F'}, {KEY_G, 'g', 'G'},
        {KEY_H, 'h', 'H'}, {KEY_J, 'j', 'J'}, {KEY_K, 'k', 'K'}, {KEY_L, 'l', 'L'},
        {KEY_SEMICOLON, ';', ':'}, {KEY_APOSTROPHE, '\'', '"'}, {KEY_GRAVE, '`', '~'},
        {KEY_BACKSLASH, '\\', '|'}, {KEY_Z, 'z', 'Z'}, {KEY_X, 'x', 'X'}, {KEY_C, 'c', 'C'},
        {KEY_V, 'v', 'V'}, {KEY_B, 'b', 'B'}, {KEY_N, 'n', 'N'}, {KEY_M, 'm', 'M'},
        {KEY_COMMA, ',', '<'}, {KEY_DOT, '.', '>'}, {KEY_SLASH, '/', '?'}, {KEY_KPASTERISK, '*', '*'},
        {KEY_SPACE, ' ', ' '},
        /* Keys that type nothing. */
        {KEY_RESERVED, 0, 0}, {KEY_LEFTCTRL, 0, 0}, {KEY_LEFTSHIFT, 0, 0}, {KEY_RIGHTSHIFT, 0, 0},
        {KEY_LEFTALT, 0, 0}, {KEY_CAPSLOCK, 0, 0}, {KEY_F1, 0, 0}, {KEY_F9, 0, 0}, {KEY_MAX, 0, 0},
        {KEY_NUMLOCK, 0, 0}, {KEY_KP8, 0, 0}, {KEY_KPMINUS, 0, 0}, {KEY_KP2, 0, 0}, {KEY_KP0, 0, 0},
        {KEY_HOME, 0, 0}, {KEY_UP, 0, 0}, {KEY_LEFT, 0, 0}, {KEY_END, 0, 0}, {KEY_DOWN, 0, 0},
        {KEY_INSERT, 0, 0},
        /* Keys that type nothing and are the console's, with Shift or without: a byte
         * from 0x80 up, which no character is. */
        {KEY_F10, (char)CONSOLE_KEY_F10, (char)CONSOLE_KEY_F10},
        {KEY_F11, (char)CONSOLE_KEY_F11, (char)CONSOLE_KEY_F11},
        {KEY_F12, (char)CONSOLE_KEY_F12, (char)CONSOLE_KEY_F12},
        {KEY_PAGEUP, (char)CONSOLE_KEY_PAGE_UP, (char)CONSOLE_KEY_PAGE_UP},
        {KEY_PAGEDOWN, (char)CONSOLE_KEY_PAGE_DOWN, (char)CONSOLE_KEY_PAGE_DOWN},
        /* What a PS/2 keyboard sends for Page Up and Page Down, after a byte its driver
         * drops: the keypad's 9 and 3. */
        {KEY_KP9, (char)CONSOLE_KEY_PAGE_UP, (char)CONSOLE_KEY_PAGE_UP},
        {KEY_KP3, (char)CONSOLE_KEY_PAGE_DOWN, (char)CONSOLE_KEY_PAGE_DOWN},
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        assert(keymap_char(keys[i].key, false) == keys[i].plain);
        assert(keymap_char(keys[i].key, true) == keys[i].shifted);
    }
    assert(KEYMAP_LEFT_SHIFT == KEY_LEFTSHIFT && KEYMAP_RIGHT_SHIFT == KEY_RIGHTSHIFT);
    assert(INPUT_EVENT_KEY == EV_KEY && INPUT_KEY_ENTER == KEY_ENTER);
    assert(!keymap_char(KEY_SPACE + 1, false) && !keymap_char(255, true) && !keymap_char(UINT32_MAX, false));
    assert(KEYMAP_F10 == KEY_F10 && KEYMAP_F11 == KEY_F11 && KEYMAP_F12 == KEY_F12 &&
           KEYMAP_PAGE_UP == KEY_PAGEUP && KEYMAP_PAGE_DOWN == KEY_PAGEDOWN &&
           KEYMAP_KEYPAD_9 == KEY_KP9 && KEYMAP_KEYPAD_3 == KEY_KP3);
    /* Every key is a character or a key of the console's, never something between: no
     * character is taken for a key, and no key for a character. */
    for (uint32_t key = 0; key < 512; key++) {
        for (int shift = 0; shift < 2; shift++) {
            char ch = keymap_char(key, shift);
            assert(!console_ring_is_key(ch) ||
                   ((uint8_t)ch >= CONSOLE_KEY_F10 && (uint8_t)ch <= CONSOLE_KEY_PAGE_DOWN));
        }
    }
    for (int key = CONSOLE_KEY_F10; key <= CONSOLE_KEY_PAGE_DOWN; key++) assert(console_ring_is_key((char)key));
    assert(!console_ring_is_key('a') && !console_ring_is_key(0x7F) && !console_ring_is_key(0) &&
           console_ring_is_key((char)0x80) && console_ring_is_key((char)0xFF));
}

/* A key of the console's goes into the ring as its one byte, when it goes down. */
static void test_console_keys_reach_the_ring(void) {
    struct virtio_kbd kbd;
    char ch;
    memset(&ring, 0, sizeof(ring));
    fresh_device(64);
    assert(start(&kbd));
    device_key(KEY_F12, 1);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED);
    device_key(KEY_F12, 0);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_NOTHING);
    assert(console_ring_take(&ring, &ch) && (uint8_t)ch == CONSOLE_KEY_F12 && !console_ring_take(&ring, &ch));
}

static void test_queue_goes_round(uint32_t queue_max) {
    struct virtio_kbd kbd;
    memset(&ring, 0, sizeof(ring));
    fresh_device(queue_max);
    assert(start(&kbd));
    /* Far more events than the queue has descriptors, and more than its 16-bit indices
     * count: each buffer comes back and is offered again, and none is lost. */
    for (unsigned i = 0; i < 40000; i++) {
        /* One event between two looks, so that the queue of one buffer loses none; and
         * not always in the oldest buffer, so that the order in which buffers come back
         * and are offered again keeps changing. */
        device.newest_first = i % 3 == 0;
        device_event(EV_KEY, KEY_A + i % 9, 1);   /* a to l */
        assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED);
        assert(typed()[0] == "asdfghjkl"[i % 9]);
        device_event(EV_KEY, KEY_A + i % 9, 0);
        assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_NOTHING);
        assert(device.held_count == kbd.size && pins_out == kbd.size);
    }
    assert(!device.dropped);
    device.newest_first = false;

    /* More events at once than there are buffers: the device loses the rest, and the
     * driver goes on. */
    for (unsigned i = 0; i < 2 * VIRTIO_KBD_BUFFERS; i++) device_event(EV_KEY, KEY_Z, 1);
    assert(device.dropped == 2 * VIRTIO_KBD_BUFFERS - kbd.size && !device.held_count);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_TYPED && strlen(typed()) == kbd.size);
    assert(device.held_count == kbd.size);
}

static void test_full_ring_and_broken_device(void) {
    struct virtio_kbd kbd;
    memset(&ring, 0, sizeof(ring));
    fresh_device(64);
    assert(start(&kbd));

    /* The shell is not reading: what does not fit in the ring is dropped, and the
     * device's buffers still go back to it. */
    for (unsigned i = 0; i < CONSOLE_RING_SIZE + 40; i++) {
        device_key(KEY_K, 1);
        device_key(KEY_K, 0);
        enum virtio_kbd_result result = virtio_kbd_serve(&kbd, &ring);
        assert(result == (i < CONSOLE_RING_SIZE - 1 ? VIRTIO_KBD_TYPED : VIRTIO_KBD_NOTHING));
    }
    assert(strlen(typed()) == CONSOLE_RING_SIZE - 1 && device.held_count == 64);

    /* The device hands back a buffer that is none of the queue's: the driver stops. */
    device.behavior = WRONG_ID;
    device_key(KEY_A, 1);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_BROKEN && !*typed());
    /* The same from a smaller queue: a number within the driver's buffers and beyond
     * the queue's. */
    fresh_device(16);
    assert(start(&kbd));
    ((struct virtio_input_event *)(void *)events_frame)[16] = (struct virtio_input_event){EV_KEY, KEY_A, 1};
    device_returns_chain(16, 8);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_BROKEN && !*typed());

    /* A buffer that cannot be offered again leaves the driver with a device it cannot
     * serve: it says so, and does not go on with a buffer fewer. */
    fresh_device(64);
    assert(start(&kbd));
    device_key(KEY_A, 1);
    pin_refused = true;
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_BROKEN);
    /* And a queue that is gone, the kernel having ended it, is no queue to serve. */
    fresh_device(64);
    assert(start(&kbd) && sys_queue_end(QUEUE_CAP) == 0);
    assert(virtio_kbd_serve(&kbd, &ring) == VIRTIO_KBD_BROKEN && !pins_out);
}

int main(void) {
    events_frame = aligned_alloc(4096, 4096);
    assert(events_frame);
    test_start();
    test_typing();
    test_keymap();
    test_console_keys_reach_the_ring();
    test_queue_goes_round(64);
    test_queue_goes_round(16);
    test_queue_goes_round(1);
    test_full_ring_and_broken_device();
    free(events_frame);
    puts("virtio keyboard driver tests passed");
    return 0;
}
