#ifndef _ADAPTERS_VIRTIO_VIRTIO_TASK_QUEUE_H_
#define _ADAPTERS_VIRTIO_VIRTIO_TASK_QUEUE_H_

#include <stdbool.h>
#include <stdint.h>
#include "cap/cap.h"
#include "device_queue.h"

/* The kernel's side of a virtio device that a task drives (ports/outbound/device_queue.h
 * has why): the device's registers and one of its queues, kept here, and the calls a task
 * makes on them. `transport` is the physical address of the device's registers, which is
 * the resource of the task's capability; `owner` is the task. One task drives a device
 * at a time, from its first call to begin until the queue is ended or the task is gone.
 *
 * Each call answers 0 or a count, or one of the EXO_QUEUE_E... values. */

/* Reset the device of kind `device_id` and bring it as far as a queue: the handshake,
 * accepting "VIRTIO 1" and nothing else, and its queue number `queue_index` set up in a
 * frame of the kernel's. The device's own registers may be read and written after this;
 * requests may be put in, and wait for virtio_task_queue_go(). Answers the queue's size. */
int virtio_task_queue_begin(exo_task_t owner, uint64_t transport, uint32_t device_id, uint32_t queue_index);

/* One byte of the device's own registers, `offset` bytes into them: read (the answer is
 * the byte), or written with `value`. */
int virtio_task_queue_config(exo_task_t owner, uint64_t transport, uint32_t offset, bool write, uint8_t value);

/* The device may use its queue from now on. */
int virtio_task_queue_go(exo_task_t owner, uint64_t transport);

/* Put a request in. `request` is the kernel's copy of what the task passed, and `copied`
 * the kernel's copy of the first buffer's bytes if that buffer is a copied one. `space`
 * is the task's address space. Answers the request's number. */
int virtio_task_queue_submit(exo_task_t owner, uint64_t space, uint64_t transport,
                             const struct exo_queue_request *request, const uint8_t *copied);

/* The oldest request the device has handed back and the task has not taken: 1 and
 * `*done`, or 0 if there is none. The device's interrupt is acknowledged first. */
int virtio_task_queue_take(exo_task_t owner, uint64_t transport, struct exo_queue_done *done);

/* Reset the device and give back everything the queue held. */
int virtio_task_queue_end(exo_task_t owner, uint64_t transport);

/* `task` is gone: end every queue it drove. */
void virtio_task_queue_task_exit(exo_task_t task);

/* The syscalls for all of the above (virtio_task_queue_syscall.c): claim `number` if it
 * is one of them, set its result in the frame and answer true; false for any other. */
struct trapframe;
bool virtio_task_queue_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf);

#endif /* !_ADAPTERS_VIRTIO_VIRTIO_TASK_QUEUE_H_ */
