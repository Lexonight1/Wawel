#ifndef _ADAPTERS_USER_DRIVERS_VIRTIO_GPU_H_
#define _ADAPTERS_USER_DRIVERS_VIRTIO_GPU_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "font_8x16.h"
#include "text_cells.h"
#include "device_queue.h"
#include "virtio/virtio_mmio.h"
#ifndef VIRTIO_UNIT_TEST
#include "user/sdk/exo_user.h" /* the calls on the device's queue; a host test brings its own */
#endif

/* A virtio GPU (VIRTIO 1.2, 5.7) showing a display of text cells: what its driver does
 * with the device, apart from being a task.
 *
 * The device holds a picture, a "resource", and shows it. Pixels reach the picture from
 * memory of the driver's, the resource's backing, when the driver asks for a rectangle
 * to be transferred; they reach the screen when it asks for a rectangle to be flushed.
 * The driver keeps no whole picture. Its backing is one row of text, 640 by 16 pixels:
 * a row whose cells changed is drawn there and transferred to its place in the picture
 * (the transfer names the rectangle in the picture and, separately, where in the backing
 * its first pixel lies; rows of pixels are a picture's width apart). So the display costs
 * ten frames and not 250, and one changed row costs one row's drawing.
 *
 * One command is with the device at a time, on the control queue: a request of the
 * command and room for the answer's header.
 *
 * The device's registers and its queue are the kernel's (ports/outbound/device_queue.h):
 * the driver holds the capability for the queue. A command is built in memory of the
 * driver's and copied by the kernel as it goes in, so that the device reads what the
 * kernel has looked at. The one command that tells the device where memory is (attach
 * backing) names the driver's frames by where they are mapped; the kernel writes their
 * addresses into its copy, and no address of the driver's choosing reaches the device. */

#define DISPLAY_WIDTH  (TEXT_COLUMNS * FONT_WIDTH)
#define DISPLAY_HEIGHT (TEXT_ROWS * FONT_HEIGHT)
#define GPU_BAND_BYTES  (DISPLAY_WIDTH * FONT_HEIGHT * 4U) /* one row of text, four bytes a pixel */
#define GPU_BAND_FRAMES (GPU_BAND_BYTES / 4096U)
_Static_assert(GPU_BAND_BYTES % 4096U == 0, "a row of text is a whole number of frames");

enum { GPU_CONTROL_QUEUE = 0 };
enum {
    GPU_CMD_RESOURCE_CREATE_2D = 0x0101, GPU_CMD_SET_SCANOUT = 0x0103,
    GPU_CMD_RESOURCE_FLUSH = 0x0104, GPU_CMD_TRANSFER_TO_HOST_2D = 0x0105,
    GPU_CMD_RESOURCE_ATTACH_BACKING = 0x0106,
    GPU_RESP_OK_NODATA = 0x1100,
};
#define GPU_FORMAT_BGRX 2U /* a pixel is blue, green, red and a byte that is ignored */
#define GPU_RESOURCE    1U /* the picture's number: the driver's to choose, and not 0 */
#define GPU_SCANOUT     0U /* the device's first screen */

struct gpu_header { uint32_t type, flags; uint64_t fence_id; uint32_t ctx_id; uint8_t ring_idx, padding[3]; };
struct gpu_rect { uint32_t x, y, width, height; };
struct gpu_resource_create_2d { struct gpu_header header; uint32_t resource_id, format, width, height; };
struct gpu_attach_backing {
    struct gpu_header header;
    uint32_t resource_id, entry_count;
    struct { uint64_t address; uint32_t length, padding; } entries[GPU_BAND_FRAMES];
};
struct gpu_set_scanout { struct gpu_header header; struct gpu_rect rect; uint32_t scanout_id, resource_id; };
struct gpu_transfer_to_host_2d {
    struct gpu_header header;
    struct gpu_rect rect;
    uint64_t offset;
    uint32_t resource_id, padding;
};
struct gpu_resource_flush { struct gpu_header header; struct gpu_rect rect; uint32_t resource_id, padding; };

/* Where a command and its answer lie in the driver's frame for them: both where a
 * structure of 8-byte alignment may. */
enum { GPU_REQUEST_OFFSET = 0, GPU_RESPONSE_OFFSET = 256 };
_Static_assert(sizeof(struct gpu_attach_backing) <= GPU_RESPONSE_OFFSET, "the longest request fits");
_Static_assert(sizeof(struct gpu_attach_backing) <= EXO_QUEUE_COPY_MAX, "and is one the kernel copies");
_Static_assert(GPU_BAND_FRAMES <= EXO_QUEUE_ADDRESSES_MAX, "with an address for every frame of the backing");
_Static_assert(GPU_RESPONSE_OFFSET % 8 == 0 && GPU_RESPONSE_OFFSET + sizeof(struct gpu_header) <= 4096,
               "and its answer is in the same frame");

struct virtio_gpu {
    cap_id_t queue;                        /* the capability for the device's control queue */
    uint8_t *commands;                     /* a frame for a command as it is built, and its answer */
    uint32_t *band;                        /* the backing: one row of text in pixels */
    uint16_t *shown;                       /* the cells as they were last drawn */
    uint32_t pending;                      /* the number of the request that is with the device */
    uint32_t request_size;                 /* how long the command being built is */
    enum { GPU_CREATE, GPU_ATTACH, GPU_SET_SCANOUT, GPU_DRAWING } stage;
    bool busy;                             /* a command is with the device */
    uint32_t undrawn;                      /* a bit for each row that has never been drawn */
    uint32_t next_row;                     /* where the search for a changed row goes on */
    uint32_t unflushed_top, unflushed_end; /* rows transferred and not yet on the screen */
    uint32_t transfers;                    /* how many, since the last flush */
};
_Static_assert(TEXT_ROWS <= 32, "a bit for each row");

enum virtio_gpu_step {
    GPU_IDLE,    /* the screen shows the cells: nothing to do until they change */
    GPU_SENT,    /* a command went to the device */
    GPU_WAITING, /* a command is still with it */
    GPU_UNSENT,  /* the kernel did not take the command: the queue is not to be used further */
};

enum virtio_gpu_result {
    GPU_NOTHING, /* the device handed nothing back */
    GPU_DONE,    /* the command is done */
    GPU_REFUSED, /* the device answered it with an error */
    GPU_BROKEN,  /* it handed back something it was never given */
};

/* Start the GPU behind the queue `queue` names: `commands` is a frame for a command and
 * its answer, `band` (GPU_BAND_FRAMES frames, one after the other) for a row of pixels,
 * `shown` for a copy of the cells. Nothing is on the screen yet: virtio_gpu_step() goes
 * on from here. False if the device is not a GPU this driver can drive; it is then left
 * reset. */
static inline bool virtio_gpu_start(struct virtio_gpu *gpu, cap_id_t queue, uint8_t *commands,
                                    uint32_t *band, uint16_t *shown) {
    int64_t size = sys_queue_begin(queue, VIRTIO_DEVICE_GPU, GPU_CONTROL_QUEUE);
    if (size <= 0) return false;
    /* A command and its answer are two buffers. */
    if (size < 2 || sys_queue_go(queue) != 0) {
        sys_queue_end(queue);
        return false;
    }
    gpu->queue = queue;
    gpu->commands = commands;
    gpu->band = band;
    gpu->shown = shown;
    gpu->stage = GPU_CREATE;
    gpu->busy = false;
    gpu->pending = gpu->request_size = 0;
    gpu->undrawn = (1U << TEXT_ROWS) - 1;
    gpu->next_row = gpu->unflushed_top = gpu->unflushed_end = gpu->transfers = 0;
    return true;
}

/* The colour of a pixel for each of the sixteen a cell can name: a PC's. */
static inline uint32_t gpu_colour(uint8_t number) {
    static const uint32_t colours[16] = {
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
    };
    return colours[number & 15];
}

/* Draw row `row` of the cells last copied into the band. */
static inline void gpu_draw_row(struct virtio_gpu *gpu, uint32_t row) {
    const uint16_t *cells = gpu->shown + row * TEXT_COLUMNS;
    uint32_t *pixel = gpu->band;
    for (uint32_t y = 0; y < FONT_HEIGHT; y++) {
        for (uint32_t column = 0; column < TEXT_COLUMNS; column++) {
            uint8_t character = (uint8_t)cells[column], colours = (uint8_t)(cells[column] >> 8);
            uint8_t dots = character >= FONT_FIRST && character <= FONT_LAST
                           ? font_8x16[character - FONT_FIRST][y] : 0;
            uint32_t ink = gpu_colour(colours & 15), paper = gpu_colour((colours >> 4) & 7);
            for (uint32_t dot = 0x80; dot; dot >>= 1) *pixel++ = dots & dot ? ink : paper;
        }
    }
}

/* The next row at or after next_row, going round, that has never been drawn or whose
 * cells are not what was last drawn; TEXT_ROWS if there is none. The cells are memory
 * another task writes as this one reads: each is read once, into the copy that the row
 * is then drawn from. */
static inline uint32_t gpu_changed_row(struct virtio_gpu *gpu, const volatile uint16_t *cells) {
    for (uint32_t tried = 0; tried < TEXT_ROWS; tried++) {
        uint32_t row = (gpu->next_row + tried) % TEXT_ROWS;
        bool changed = gpu->undrawn & (1U << row);
        for (uint32_t i = row * TEXT_COLUMNS; i < (row + 1) * TEXT_COLUMNS; i++) {
            uint16_t cell = cells[i];
            if (cell != gpu->shown[i]) {
                gpu->shown[i] = cell;
                changed = true;
            }
        }
        if (changed) return row;
    }
    return TEXT_ROWS;
}

/* A request of `size` bytes and kind `type`, cleared, in the driver's frame for it. The
 * frame is aligned for any command: it is a page. */
static inline void *gpu_request(struct virtio_gpu *gpu, uint32_t type, uint32_t size) {
    void *place = gpu->commands + GPU_REQUEST_OFFSET;
    struct gpu_header *request = place;
    for (uint32_t i = 0; i < size; i++) gpu->commands[GPU_REQUEST_OFFSET + i] = 0;
    request->type = type;
    gpu->request_size = size;
    return request;
}

/* Do the next thing there is to do, if no command is with the device: a step of setting
 * the picture up, the transfer of a row whose cells changed, or the flush that puts the
 * transferred rows on the screen. `cells` is the display's TEXT_ROWS rows. */
/* Rows of the picture, across its whole width, a field at a time: the driver is a
 * built-in task with no memcpy(), and to copy a rectangle from a constant the compiler
 * calls one (for ARM it did; the build's check of the drivers' symbols refused it). */
static inline void gpu_rows(struct gpu_rect *rect, uint32_t top, uint32_t height) {
    rect->x = 0;
    rect->y = top;
    rect->width = DISPLAY_WIDTH;
    rect->height = height;
}

static inline enum virtio_gpu_step virtio_gpu_step(struct virtio_gpu *gpu,
                                                   const volatile uint16_t *cells) {
    if (gpu->busy) return GPU_WAITING;
    if (gpu->stage == GPU_CREATE) {
        struct gpu_resource_create_2d *create =
            gpu_request(gpu, GPU_CMD_RESOURCE_CREATE_2D, sizeof(*create));
        create->resource_id = GPU_RESOURCE;
        create->format = GPU_FORMAT_BGRX;
        create->width = DISPLAY_WIDTH;
        create->height = DISPLAY_HEIGHT;
    } else if (gpu->stage == GPU_ATTACH) {
        struct gpu_attach_backing *attach =
            gpu_request(gpu, GPU_CMD_RESOURCE_ATTACH_BACKING, sizeof(*attach));
        attach->resource_id = GPU_RESOURCE;
        attach->entry_count = GPU_BAND_FRAMES;
        /* Where each frame is, the kernel writes: it is named below by where it is mapped. */
        for (uint32_t i = 0; i < GPU_BAND_FRAMES; i++) attach->entries[i].length = 4096;
    } else if (gpu->stage == GPU_SET_SCANOUT) {
        struct gpu_set_scanout *scanout = gpu_request(gpu, GPU_CMD_SET_SCANOUT, sizeof(*scanout));
        gpu_rows(&scanout->rect, 0, DISPLAY_HEIGHT);
        scanout->scanout_id = GPU_SCANOUT;
        scanout->resource_id = GPU_RESOURCE;
    } else {
        /* Cells that never stop changing must not keep the screen waiting: after a
         * screenful of transfers comes a flush, whatever else has changed. */
        uint32_t row = gpu->transfers < TEXT_ROWS ? gpu_changed_row(gpu, cells) : TEXT_ROWS;
        if (row < TEXT_ROWS) {
            gpu_draw_row(gpu, row);
            struct gpu_transfer_to_host_2d *transfer =
                gpu_request(gpu, GPU_CMD_TRANSFER_TO_HOST_2D, sizeof(*transfer));
            /* The row's place in the picture; its pixels start the backing. */
            gpu_rows(&transfer->rect, row * FONT_HEIGHT, FONT_HEIGHT);
            transfer->offset = 0;
            transfer->resource_id = GPU_RESOURCE;
            gpu->undrawn &= ~(1U << row);
            gpu->next_row = (row + 1) % TEXT_ROWS;
            gpu->transfers++;
            bool none = gpu->unflushed_top == gpu->unflushed_end;
            if (none || row < gpu->unflushed_top) gpu->unflushed_top = row;
            if (none || row >= gpu->unflushed_end) gpu->unflushed_end = row + 1;
        } else if (gpu->unflushed_top != gpu->unflushed_end) {
            struct gpu_resource_flush *flush = gpu_request(gpu, GPU_CMD_RESOURCE_FLUSH, sizeof(*flush));
            gpu_rows(&flush->rect, gpu->unflushed_top * FONT_HEIGHT,
                     (gpu->unflushed_end - gpu->unflushed_top) * FONT_HEIGHT);
            flush->resource_id = GPU_RESOURCE;
            gpu->unflushed_top = gpu->unflushed_end = gpu->transfers = 0;
        } else {
            return GPU_IDLE;
        }
    }
    /* An answer the device does not write is not an answer. */
    void *answer_place = gpu->commands + GPU_RESPONSE_OFFSET;
    struct gpu_header *answer = answer_place;
    answer->type = 0;

    /* The command, which the kernel copies, and room for the answer, which the device
     * writes; for attach backing, the frames whose addresses the kernel is to write in. */
    struct exo_queue_request request;
    request.buffer_count = 2;
    request.buffers[0].vaddr = (uint64_t)(uintptr_t)(gpu->commands + GPU_REQUEST_OFFSET);
    request.buffers[0].length = gpu->request_size;
    request.buffers[0].flags = EXO_QUEUE_COPIED;
    request.buffers[1].vaddr = (uint64_t)(uintptr_t)answer;
    request.buffers[1].length = sizeof(*answer);
    request.buffers[1].flags = EXO_QUEUE_DEVICE_WRITES;
    request.address_count = gpu->stage == GPU_ATTACH ? GPU_BAND_FRAMES : 0;
    for (uint32_t i = 0; i < request.address_count; i++) {
        request.addresses[i].vaddr = (uint64_t)(uintptr_t)gpu->band + i * 4096U;
        request.addresses[i].offset = (uint32_t)(offsetof(struct gpu_attach_backing, entries) +
                                                 i * sizeof(((struct gpu_attach_backing *)0)->entries[0]));
        request.addresses[i].reserved = 0;
    }
    int64_t number = sys_queue_submit(gpu->queue, &request);
    if (number < 0) return GPU_UNSENT;
    gpu->pending = (uint32_t)number;
    gpu->busy = true;
    return GPU_SENT;
}

/* The device interrupted: see whether the command came back, and how. */
static inline enum virtio_gpu_result virtio_gpu_interrupt(struct virtio_gpu *gpu) {
    struct exo_queue_done done;
    enum virtio_gpu_result result = GPU_NOTHING;
    for (;;) {
        int64_t taken = sys_queue_take(gpu->queue, &done);
        if (taken == 0) return result;
        /* The one request there is, and only while it is with the device; anything else,
         * or the kernel's word that the device handed back what it was never given. */
        if (taken != 1 || !gpu->busy || done.request != gpu->pending) return GPU_BROKEN;
        gpu->busy = false;
        const void *answer_place = gpu->commands + GPU_RESPONSE_OFFSET;
        const volatile struct gpu_header *answer = answer_place;
        if (done.written < sizeof(*answer) || answer->type != GPU_RESP_OK_NODATA) return GPU_REFUSED;
        if (gpu->stage != GPU_DRAWING) gpu->stage++;
        result = GPU_DONE;
    }
}

#endif /* !_ADAPTERS_USER_DRIVERS_VIRTIO_GPU_H_ */
