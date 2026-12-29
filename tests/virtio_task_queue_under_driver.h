/* For the host test of a driver that drives its virtio device through the kernel: the
 * kernel's own code for the device's queue (adapters/virtio/virtio_task_queue.c), what
 * that code needs of the kernel around it, and the six calls as the driver makes them,
 * answered by that code. With the model of the transport (virtio_transport_model.h),
 * which this includes, the test's device sees what a real one would.
 *
 * The including test defines, after this, the task's memory: exo_cap_pin_dma_frame() and
 * exo_cap_unpin_dma_range(), which say which of the driver's buffers the kernel may pin. */
#ifndef VIRTIO_TASK_QUEUE_UNDER_DRIVER_H
#define VIRTIO_TASK_QUEUE_UNDER_DRIVER_H

#define VIRTIO_UNIT_TEST
#define VIRTIO_TASK_QUEUE_RESET_US 4ULL /* a wait of four clock readings: the clock ticks when read */
#include "../adapters/virtio/virtio_task_queue.c"
#include "virtio_transport_model.h"

static uint8_t *kernel_frame;
uint64_t pmm_alloc_frame(void) {
    assert(!kernel_frame);
    kernel_frame = aligned_alloc(4096, 4096);
    assert(kernel_frame);
    memset(kernel_frame, 0xA5, 4096);
    return (uint64_t)(uintptr_t)kernel_frame;
}
void pmm_free_frame(uint64_t frame) {
    assert(kernel_frame && frame == (uint64_t)(uintptr_t)kernel_frame);
    free(kernel_frame);
    kernel_frame = 0;
}
static uint64_t clock_readings;
uint64_t arch_clock_us(void) { return clock_readings++; }
void arch_cpu_pause(void) {}
void kprint(const char *text) { (void)text; }

/* A kernel that drives no device yet. */
static void kernel_forgets(void) {
    if (kernel_frame) pmm_free_frame((uint64_t)(uintptr_t)kernel_frame);
    memset(queues, 0, sizeof(queues));
}

/* The driver's task, its address space and its capability for the device's queue. */
enum { OWNER = 7, SPACE = 0x1000, QUEUE_CAP = 0x10001 };
#define TRANSPORT ((uint64_t)(uintptr_t)&registers_stand_in)

__attribute__((unused)) static int64_t sys_queue_begin(cap_id_t queue, uint32_t kind, uint32_t queue_index) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_begin(OWNER, TRANSPORT, kind, queue_index);
}
__attribute__((unused)) static int64_t sys_queue_config_read(cap_id_t queue, uint32_t offset) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_config(OWNER, TRANSPORT, offset, false, 0);
}
__attribute__((unused)) static int64_t sys_queue_config_write(cap_id_t queue, uint32_t offset, uint8_t value) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_config(OWNER, TRANSPORT, offset, true, value);
}
__attribute__((unused)) static int64_t sys_queue_go(cap_id_t queue) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_go(OWNER, TRANSPORT);
}
/* As the syscall does it: a copied buffer's bytes are read from the task and passed on. */
__attribute__((unused)) static int64_t sys_queue_submit(cap_id_t queue, const struct exo_queue_request *request) {
    assert(queue == QUEUE_CAP);
    bool copied = request->buffer_count && (request->buffers[0].flags & EXO_QUEUE_COPIED);
    return virtio_task_queue_submit(OWNER, SPACE, TRANSPORT, request,
                                    copied ? (const uint8_t *)(uintptr_t)request->buffers[0].vaddr : 0);
}
__attribute__((unused)) static int64_t sys_queue_take(cap_id_t queue, struct exo_queue_done *done) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_take(OWNER, TRANSPORT, done);
}
__attribute__((unused)) static int64_t sys_queue_end(cap_id_t queue) {
    assert(queue == QUEUE_CAP);
    return virtio_task_queue_end(OWNER, TRANSPORT);
}

#endif
