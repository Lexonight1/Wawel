/* Host test of the virtio GPU driver's device logic, on top of the kernel's side of the
 * device's queue (adapters/virtio/virtio_task_queue.c), against a model of the device: the
 * transport's registers, the control queue, and the picture the device holds and shows.
 * The driver's calls on the queue are answered by the kernel's code itself, so what the
 * model sees is what a real device would. It checks every command's shape and the order
 * they come in, and does what each asks the way QEMU's device does; the test then
 * compares the screen, pixel by pixel, with its own drawing of the text cells. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "virtio_task_queue_under_driver.h"
#include "../adapters/user/drivers/virtio_gpu.h"

enum { PIXELS = DISPLAY_WIDTH * DISPLAY_HEIGHT, STRIDE = DISPLAY_WIDTH * 4 };
enum { GPU_ERROR_UNSPECIFIED = 0x1200 };

/* The device. */
static struct virtio_device {
    VIRTIO_TRANSPORT_FIELDS
    uint16_t seen;                 /* how far it has read the avail ring */
    bool holding;                  /* a command it has taken and not answered */
    bool holds;                    /* it answers only when device_answers() says so */
    bool created, attached, scanned_out;
    uint64_t backing[GPU_BAND_FRAMES];
    unsigned commands, transfers, flushes;
    struct gpu_rect last_flush;
    enum { ANSWERS, REFUSES, SHORT_ANSWER, NO_ANSWER, WRONG_ID } behavior;
} device;
#define VIRTIO_MODEL_QUEUE GPU_CONTROL_QUEUE
static uint32_t picture[PIXELS]; /* the resource: what transfers have brought in */
static uint32_t screen[PIXELS];  /* what has been flushed */

static uint8_t *commands; /* the driver's frame for a command and its answer */
static uint32_t *band;
static uint16_t *shown;
static uint16_t cells[TEXT_COLUMNS * TEXT_ROWS];

/* The task's memory, as far as the kernel may pin it for the device: the answer's place
 * in the frame for commands, and the frames of the band, each whole and for the device
 * to write as well as read. A test can have the kernel refuse. */
static unsigned answer_pins, band_pins;
static bool pin_refused;
cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t vaddr, size_t length,
                               bool device_writes, uint64_t *phys_addr) {
    uintptr_t start = (uintptr_t)vaddr, first = (uintptr_t)band;
    assert(owner == OWNER && space == SPACE && device_writes);
    if (pin_refused) return EXO_INVALID_CAP;
    *phys_addr = vaddr;
    if (start == (uintptr_t)commands + GPU_RESPONSE_OFFSET && length == sizeof(struct gpu_header)) {
        answer_pins++;
        return 1;
    }
    if (start >= first && start < first + GPU_BAND_BYTES && (start - first) % 4096 == 0 && length == 4096) {
        band_pins++;
        return 2;
    }
    return EXO_INVALID_CAP;
}
bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count) {
    for (; *count; (*count)--) {
        unsigned *pins = segments[*count - 1].pin == 1 ? &answer_pins : &band_pins;
        assert(*pins);
        (*pins)--;
    }
    return true;
}

static void device_forgets(void) {
    device.seen = 0;
    device.holding = false;
    device.created = device.attached = device.scanned_out = false;
}

static bool inside_picture(const struct gpu_rect *rect) {
    return rect->width && rect->height && rect->x <= DISPLAY_WIDTH && rect->y <= DISPLAY_HEIGHT &&
           rect->width <= DISPLAY_WIDTH - rect->x && rect->height <= DISPLAY_HEIGHT - rect->y;
}

/* One byte of the resource's backing: the frames the driver attached, end to end. */
static uint8_t backing_byte(uint64_t offset) {
    assert(offset < GPU_BAND_BYTES);
    return *(const uint8_t *)(uintptr_t)(device.backing[offset / 4096] + offset % 4096);
}

/* Do what the command of `size` bytes at `request` asks; the answer's type. */
static uint32_t device_executes(const void *request, uint32_t size) {
    const struct gpu_header *header = request;
    assert(size >= sizeof(*header) && !header->flags && !header->fence_id && !header->ctx_id);
    switch (header->type) {
    case GPU_CMD_RESOURCE_CREATE_2D: {
        const struct gpu_resource_create_2d *create = request;
        assert(size == sizeof(*create) && !device.created);
        assert(create->resource_id == GPU_RESOURCE && create->resource_id != 0);
        assert(create->format == GPU_FORMAT_BGRX);
        assert(create->width == DISPLAY_WIDTH && create->height == DISPLAY_HEIGHT);
        device.created = true;
        memset(picture, 0, sizeof(picture));
        return GPU_RESP_OK_NODATA;
    }
    case GPU_CMD_RESOURCE_ATTACH_BACKING: {
        const struct gpu_attach_backing *attach = request;
        assert(size == sizeof(*attach) && device.created && !device.attached);
        assert(attach->resource_id == GPU_RESOURCE && attach->entry_count == GPU_BAND_FRAMES);
        for (unsigned i = 0; i < GPU_BAND_FRAMES; i++) {
            /* The driver's own frames, each whole, in the order it draws through them. */
            assert(attach->entries[i].address == (uintptr_t)band + i * 4096U);
            assert(attach->entries[i].length == 4096 && !attach->entries[i].padding);
            device.backing[i] = attach->entries[i].address;
        }
        device.attached = true;
        return GPU_RESP_OK_NODATA;
    }
    case GPU_CMD_SET_SCANOUT: {
        const struct gpu_set_scanout *scanout = request;
        assert(size == sizeof(*scanout) && device.created);
        assert(scanout->scanout_id == GPU_SCANOUT && scanout->resource_id == GPU_RESOURCE);
        assert(scanout->rect.x == 0 && scanout->rect.y == 0 &&
               scanout->rect.width == DISPLAY_WIDTH && scanout->rect.height == DISPLAY_HEIGHT);
        device.scanned_out = true;
        return GPU_RESP_OK_NODATA;
    }
    case GPU_CMD_TRANSFER_TO_HOST_2D: {
        const struct gpu_transfer_to_host_2d *transfer = request;
        assert(size == sizeof(*transfer) && device.attached && device.scanned_out);
        assert(transfer->resource_id == GPU_RESOURCE && !transfer->padding);
        assert(inside_picture(&transfer->rect));
        /* As QEMU's device does it: the rectangle's first pixel is at `offset` in the
         * backing, and each row of it a picture's width further on. */
        for (uint32_t h = 0; h < transfer->rect.height; h++) {
            for (uint32_t x = 0; x < transfer->rect.width * 4; x++) {
                uint8_t *target = (uint8_t *)&picture[(transfer->rect.y + h) * DISPLAY_WIDTH + transfer->rect.x];
                target[x] = backing_byte(transfer->offset + (uint64_t)STRIDE * h + x);
            }
        }
        device.transfers++;
        return GPU_RESP_OK_NODATA;
    }
    case GPU_CMD_RESOURCE_FLUSH: {
        const struct gpu_resource_flush *flush = request;
        assert(size == sizeof(*flush) && device.scanned_out);
        assert(flush->resource_id == GPU_RESOURCE && !flush->padding && inside_picture(&flush->rect));
        for (uint32_t y = flush->rect.y; y < flush->rect.y + flush->rect.height; y++)
            memcpy(&screen[y * DISPLAY_WIDTH + flush->rect.x], &picture[y * DISPLAY_WIDTH + flush->rect.x],
                   flush->rect.width * 4);
        device.flushes++;
        device.last_flush = flush->rect;
        return GPU_RESP_OK_NODATA;
    }
    default:
        return GPU_ERROR_UNSPECIFIED;
    }
}

/* The device answers the command it holds. */
static void device_answers(void) {
    const struct virtq_desc *desc = device_desc();
    assert(device.holding);
    device.holding = false;
    /* A chain of two: the request, which is the kernel's copy of the command and lies
     * in the kernel's frame, and room for the answer's header, which the device writes
     * into the driver's own. */
    uintptr_t start = (uintptr_t)kernel_frame, end = start + 4096;
    assert(desc[0].flags == DESC_NEXT && desc[0].next == 1 && desc[1].flags == DESC_WRITE);
    assert(desc[1].len == sizeof(struct gpu_header));
    assert(desc[0].addr >= start && desc[0].addr + desc[0].len <= end && desc[0].addr % 8 == 0);
    assert(desc[1].addr == (uintptr_t)commands + GPU_RESPONSE_OFFSET && answer_pins == 1);
    struct gpu_header *answer = (struct gpu_header *)(uintptr_t)desc[1].addr;

    uint32_t type = device.behavior == REFUSES
                    ? GPU_ERROR_UNSPECIFIED : device_executes((const void *)(uintptr_t)desc[0].addr, desc[0].len);
    if (device.behavior != NO_ANSWER) *answer = (struct gpu_header){.type = type};
    device.commands++;
    device_returns_chain(device.behavior == WRONG_ID ? 1 : 0,
                         device.behavior == SHORT_ANSWER ? 4 : sizeof(*answer));
}

/* The driver said the queue has something new: the device takes the command. */
static void device_takes_queue(void) {
    const uint16_t *avail = device_avail();
    /* One command at a time, and its chain starts at the first descriptor. */
    assert((uint16_t)(avail[1] - device.seen) == 1 && !device.holding);
    assert(avail[2 + device.seen++ % device.queue_num] == 0);
    device.holding = true;
    if (!device.holds) device_answers();
}

#define VIRTIO_TRANSPORT_MODEL_BODY
#include "virtio_transport_model.h"

/* This driver asks nothing of the device's own registers. */
uint8_t virtio_test_config_read(volatile uint32_t *registers, uint32_t offset) {
    (void)registers; (void)offset;
    abort();
}
void virtio_test_config_write(volatile uint32_t *registers, uint32_t offset, uint8_t value) {
    (void)registers; (void)offset; (void)value;
    abort();
}

/* The test's own drawing of the cells, to hold the screen against. */
static uint32_t expected_pixel(const uint16_t *text, unsigned x, unsigned y) {
    static const uint32_t colours[16] = { /* blue, green, red in a pixel's low three bytes */
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
    };
    uint16_t cell = text[y / FONT_HEIGHT * TEXT_COLUMNS + x / FONT_WIDTH];
    unsigned character = cell & 0xFF, ink = cell >> 8 & 15, paper = cell >> 12 & 7;
    bool printable = character >= ' ' && character <= '~';
    bool dot = printable && font_8x16[character - ' '][y % FONT_HEIGHT] & (0x80 >> x % FONT_WIDTH);
    return colours[dot ? ink : paper];
}

static void assert_screen_shows(const uint16_t *text) {
    for (unsigned y = 0; y < DISPLAY_HEIGHT; y++)
        for (unsigned x = 0; x < DISPLAY_WIDTH; x++)
            if (screen[y * DISPLAY_WIDTH + x] != expected_pixel(text, x, y)) {
                fprintf(stderr, "pixel %u,%u is %06x, expected %06x\n", x, y,
                        screen[y * DISPLAY_WIDTH + x], expected_pixel(text, x, y));
                abort();
            }
}

/* A fresh GPU. The driver's queue and band are in memory of anything but zeroes; its
 * copy of the cells is all zeroes, as the cells are and as a new frame is, so that only
 * the driver's own account of what it has drawn tells it to draw them. */
static void fresh_device(uint32_t queue_max) {
    kernel_forgets();
    answer_pins = band_pins = 0;
    pin_refused = false;
    memset(&device, 0, sizeof(device));
    device.version = VIRTIO_VERSION;
    device.device_id = VIRTIO_DEVICE_GPU;
    device.features[0] = 0xFFFFFFFF;
    device.features[1] = VIRTIO_F_VERSION_1 | 1U << 1;
    device.queue_max = queue_max;
    memset(commands, 0xA5, 4096);
    memset(band, 0x5A, GPU_BAND_BYTES);
    memset(shown, 0, sizeof(cells));
    memset(screen, 0x77, sizeof(screen));
    memset(cells, 0, sizeof(cells));
}

static bool start(struct virtio_gpu *gpu) {
    return virtio_gpu_start(gpu, QUEUE_CAP, commands, band, shown);
}

/* Step and take interrupts until the driver has nothing left to do; how many commands
 * that took. */
static unsigned run(struct virtio_gpu *gpu) {
    unsigned before = device.commands;
    for (;;) {
        enum virtio_gpu_step step = virtio_gpu_step(gpu, cells);
        if (step == GPU_IDLE) break;
        assert(step == GPU_SENT && gpu->busy && device.interrupt);
        assert(virtio_gpu_step(gpu, cells) == GPU_WAITING);
        assert(virtio_gpu_interrupt(gpu) == GPU_DONE && !device.interrupt && !gpu->busy);
        assert(device.commands - before < 1000);
    }
    assert(virtio_gpu_interrupt(gpu) == GPU_NOTHING);
    return device.commands - before;
}

static void write_text(unsigned row, unsigned column, const char *text, uint8_t colours) {
    for (; *text; text++, column++) cells[row * TEXT_COLUMNS + column] = (uint16_t)((uint8_t)*text | colours << 8);
}

static void test_start(void) {
    struct virtio_gpu gpu;
    const uint32_t all = STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK;

    /* The device takes the driver, which accepts nothing of what it offers but
     * "VIRTIO 1". No command has gone out. */
    fresh_device(64);
    memset(&gpu, 0xFF, sizeof(gpu)); /* whatever was on the task's stack */
    assert(start(&gpu) && device.resets == 1 && device.status == all);
    assert(device.accepted[0] == 0 && device.accepted[1] == VIRTIO_F_VERSION_1);
    assert(device.queue_num == 64 && !device.commands && !gpu.busy);
    fresh_device(2); /* the smallest queue that holds a command and its answer */
    assert(start(&gpu) && device.queue_num == 2);

    /* Not a GPU: left as it was found. */
    fresh_device(64);
    device.device_id = VIRTIO_DEVICE_INPUT;
    assert(!start(&gpu) && device.resets == 0 && device.status == 0);
    /* A queue too small for a command and its answer: the device is left reset, and the
     * kernel's frame for the queue is given back. */
    fresh_device(1);
    assert(!start(&gpu) && device.status == 0 && device.resets == 2 && !kernel_frame);
    /* A queue still in use, a device that refuses the features: told, and not started. */
    fresh_device(64);
    device.queue_stays_ready = true;
    assert(!start(&gpu) && (device.status & STATUS_FAILED) && !(device.status & STATUS_DRIVER_OK));
    fresh_device(64);
    device.refuses_features = true;
    assert(!start(&gpu) && (device.status & STATUS_FAILED) && !(device.status & STATUS_DRIVER_OK));
}

static void test_drawing(void) {
    struct virtio_gpu gpu;
    fresh_device(64);
    assert(start(&gpu));

    /* Setting up is three commands; then every row is drawn once, whatever its cells
     * hold, and one flush puts the whole picture on the screen. */
    write_text(0, 0, "=== Standalone shell.elf + ExoFS Ready! ===", 0x0F);
    write_text(24, 75, "exo> ", 0x0F);
    assert(run(&gpu) == 3 + TEXT_ROWS + 1);
    assert(device.created && device.attached && device.scanned_out);
    /* The frames of the band are the device's to read from now on: pinned, each once.
     * The answer's place is pinned only while a command is out. */
    assert(band_pins == GPU_BAND_FRAMES && answer_pins == 0);
    assert(device.transfers == TEXT_ROWS && device.flushes == 1);
    assert(device.last_flush.y == 0 && device.last_flush.height == DISPLAY_HEIGHT &&
           device.last_flush.x == 0 && device.last_flush.width == DISPLAY_WIDTH);
    assert_screen_shows(cells);
    /* Nothing changed: nothing is sent. */
    assert(run(&gpu) == 0);

    /* One row changed: one transfer, and a flush of that row alone. */
    write_text(3, 10, "Hello, RISC-V!", 0x0F);
    assert(run(&gpu) == 2 && device.transfers == TEXT_ROWS + 1 && device.flushes == 2);
    assert(device.last_flush.y == 3 * FONT_HEIGHT && device.last_flush.height == FONT_HEIGHT);
    assert_screen_shows(cells);

    /* Rows apart: a transfer each, and one flush that spans them. */
    write_text(22, 0, "below", 0x0F);
    write_text(6, 70, "above", 0x0F);
    write_text(14, 40, "between", 0x0F);
    assert(run(&gpu) == 4 && device.flushes == 3);
    assert(device.last_flush.y == 6 * FONT_HEIGHT && device.last_flush.height == 17 * FONT_HEIGHT);
    assert_screen_shows(cells);

    /* Every colour a cell can name, as ink and as paper; a cell's top bit is not a
     * paper colour. Characters the font does not have are blank paper. */
    for (unsigned i = 0; i < 256; i++) cells[5 * TEXT_COLUMNS + i] = (uint16_t)('#' | i << 8);
    for (unsigned i = 0; i < 256; i++) cells[10 * TEXT_COLUMNS + i] = (uint16_t)(i | 0x4E00);
    run(&gpu);
    assert_screen_shows(cells);
    /* The top left pixel of a cell is its paper: the same with and without the top bit. */
#define PAPER_OF(cell) screen[(cell) / TEXT_COLUMNS * FONT_HEIGHT * DISPLAY_WIDTH + (cell) % TEXT_COLUMNS * FONT_WIDTH]
    assert(PAPER_OF(5 * TEXT_COLUMNS + 0xF1) == PAPER_OF(5 * TEXT_COLUMNS + 0x71) &&
           PAPER_OF(5 * TEXT_COLUMNS + 0x71) == 0xAAAAAA && PAPER_OF(5 * TEXT_COLUMNS + 0x1E) == 0x0000AA);
#undef PAPER_OF

    /* The whole screen scrolls: every row once, one flush. */
    memmove(cells, cells + TEXT_COLUMNS, sizeof(cells) - TEXT_COLUMNS * sizeof(cells[0]));
    for (unsigned row = 0; row < TEXT_ROWS; row++) cells[row * TEXT_COLUMNS + 79] = (uint16_t)('A' + row) | 0x0F00;
    unsigned flushes = device.flushes;
    assert(run(&gpu) == TEXT_ROWS + 1 && device.flushes == flushes + 1);
    assert_screen_shows(cells);
}

/* Cells that change after every transfer do not keep the screen waiting for ever. */
static void test_cells_that_keep_changing(void) {
    struct virtio_gpu gpu;
    fresh_device(64);
    assert(start(&gpu));
    run(&gpu);
    unsigned flushes = device.flushes, transfers = device.transfers;
    for (unsigned i = 0; i < 10 * TEXT_ROWS; i++) {
        cells[i % 3 * TEXT_COLUMNS]++;
        assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_DONE);
        /* Never more than a screenful of transfers between two flushes. */
        assert(device.transfers - transfers <= (device.flushes - flushes + 1) * TEXT_ROWS);
    }
    assert(device.flushes - flushes >= 9);
    run(&gpu);
    assert_screen_shows(cells);
}

/* A row that changes at every step does not keep another from being drawn: the search
 * for a changed row goes on from where it last found one. */
static void test_rows_take_turns(void) {
    struct virtio_gpu gpu;
    fresh_device(64);
    assert(start(&gpu));
    run(&gpu);
    write_text(20, 0, "waiting its turn", 0x0F);
    for (unsigned i = 0; i < 4; i++) {
        cells[0]++;
        assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_DONE);
    }
    for (unsigned y = 20 * FONT_HEIGHT; y < 21 * FONT_HEIGHT; y++)
        for (unsigned x = 0; x < DISPLAY_WIDTH; x++)
            assert(picture[y * DISPLAY_WIDTH + x] == expected_pixel(cells, x, y));
}

static void test_held_command(void) {
    struct virtio_gpu gpu;
    fresh_device(64);
    assert(start(&gpu));
    run(&gpu);

    /* While a command is with the device nothing else is sent, however the cells change. */
    device.holds = true;
    write_text(2, 0, "first", 0x0F);
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && device.holding && answer_pins == 1);
    write_text(2, 0, "FIRST", 0x0F);
    write_text(8, 0, "second", 0x0F);
    unsigned commands = device.commands;
    assert(virtio_gpu_step(&gpu, cells) == GPU_WAITING && virtio_gpu_interrupt(&gpu) == GPU_NOTHING);
    assert(device.commands == commands && gpu.busy);
    device_answers();
    device.holds = false;
    assert(virtio_gpu_interrupt(&gpu) == GPU_DONE);
    /* What changed meanwhile is drawn next, the row already sent included. */
    run(&gpu);
    assert_screen_shows(cells);
}

static struct virtio_gpu ready_gpu(void) {
    struct virtio_gpu gpu;
    fresh_device(64);
    assert(start(&gpu));
    run(&gpu);
    write_text(1, 1, "x", 0x0F);
    return gpu;
}

static void test_device_faults(void) {
    struct virtio_gpu gpu;

    /* The device answers a command with an error. */
    gpu = ready_gpu();
    device.behavior = REFUSES;
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_REFUSED);
    /* Also while the picture is being set up. */
    fresh_device(64);
    assert(start(&gpu));
    device.behavior = REFUSES;
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_REFUSED);
    assert(gpu.stage == GPU_CREATE);

    /* It hands the chain back without an answer in it: half a header, or none written
     * where the last command's answer still lay. */
    gpu = ready_gpu();
    device.behavior = SHORT_ANSWER;
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_REFUSED);
    gpu = ready_gpu();
    device.behavior = NO_ANSWER;
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_REFUSED);

    /* It hands back a chain that is not the command's, or one when it holds none. */
    gpu = ready_gpu();
    device.behavior = WRONG_ID;
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_BROKEN);
    gpu = ready_gpu();
    run(&gpu);
    device_returns_chain(0, sizeof(struct gpu_header));
    assert(virtio_gpu_interrupt(&gpu) == GPU_BROKEN);
    /* Or the same command twice. */
    gpu = ready_gpu();
    assert(virtio_gpu_step(&gpu, cells) == GPU_SENT);
    device_returns_chain(0, sizeof(struct gpu_header));
    assert(virtio_gpu_interrupt(&gpu) == GPU_BROKEN);

    /* The kernel does not take a command (it will not pin the answer's place): the
     * driver is told, and no command is counted as being with the device. */
    gpu = ready_gpu();
    pin_refused = true;
    unsigned commands_before = device.commands;
    assert(virtio_gpu_step(&gpu, cells) == GPU_UNSENT && !gpu.busy && device.commands == commands_before);
    /* A queue that is gone, the kernel having ended it, is no queue to use. */
    gpu = ready_gpu();
    assert(sys_queue_end(QUEUE_CAP) == 0 && !band_pins && !answer_pins && !kernel_frame);
    assert(virtio_gpu_step(&gpu, cells) == GPU_UNSENT && virtio_gpu_interrupt(&gpu) == GPU_BROKEN);
    /* The frames of the band cannot be pinned: the picture is never set up. */
    fresh_device(64);
    assert(start(&gpu) && virtio_gpu_step(&gpu, cells) == GPU_SENT && virtio_gpu_interrupt(&gpu) == GPU_DONE);
    pin_refused = true;
    assert(gpu.stage == GPU_ATTACH && virtio_gpu_step(&gpu, cells) == GPU_UNSENT && !band_pins && !device.attached);
}

int main(void) {
    commands = aligned_alloc(4096, 4096);
    band = aligned_alloc(4096, GPU_BAND_BYTES);
    shown = aligned_alloc(4096, 4096);
    assert(commands && band && shown);
    test_start();
    test_drawing();
    test_cells_that_keep_changing();
    test_rows_take_turns();
    test_held_command();
    test_device_faults();
    free(commands);
    free(band);
    free(shown);
    puts("virtio GPU driver tests passed");
    return 0;
}
