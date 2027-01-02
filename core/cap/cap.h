#ifndef _EXO_CAP_H_
#define _EXO_CAP_H_

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define EXO_MAX_CAPS    1024
#define EXO_INVALID_CAP 0

/* 64 bits, of which the top one is never set: see the layout in cap.c. Carry an ID
 * only in a cap_id_t or a 64-bit register, never in a 32-bit field or an int. */
typedef uint64_t cap_id_t;
typedef uint32_t exo_task_t;

enum cap_type {
    CAP_NONE = 0,
    CAP_FRAME,      /* 4 KiB PMM-managed physical RAM frame */
    CAP_MMIO,       /* Device physical MMIO page */
    CAP_IRQ,        /* Hardware IRQ line ownership */
    CAP_DISK,       /* The boot disk, through SYS_DISK_READ / SYS_DISK_WRITE and async block I/O */
    CAP_INSPECT,    /* System-wide task & capability table inspection authority */
    CAP_REPLY,      /* One-shot return-channel capability bound to creator's task ID */
    CAP_ENDPOINT,   /* Send authority bound to the task that created the endpoint */
    CAP_SYNC_REPLY, /* Kernel-created, one-shot synchronous reply authority */
    CAP_NOTIFICATION, /* Sticky event bound to its creating task */
    CAP_DOORBELL,    /* Coalescing mailbox token endpoint bound to its creating task */
    CAP_DMA_PIN,     /* Kernel-owned reference keeping a frame alive for DMA */
    CAP_DEVICES,     /* The machine's devices: listing them, and a capability for any of them */
    CAP_TIME_SLICE,  /* One slice of the machine's CPU time: its holder's turn in the scheduler's round */
    CAP_TIME_POOL,   /* The time slices nobody holds: the right to take one */
    CAP_DEVICE_QUEUE, /* A device's queue, held by the kernel: the right to drive the device through it */
#ifdef EXO_AHCI_PROBE_TEST
    CAP_PCI_CONFIG,  /* Experimental read-only PCI configuration access */
#endif
};

#define CAP_RIGHT_READ   (1u << 0)
#define CAP_RIGHT_WRITE  (1u << 1)
#define CAP_RIGHT_EXEC   (1u << 2)
#define CAP_RIGHT_GRANT  (1u << 3)
#define CAP_RIGHT_ALL    (CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_EXEC | CAP_RIGHT_GRANT)

struct exo_cap {
    cap_id_t   id;
    exo_task_t owner;
    uint16_t   type;
    uint16_t   rights;
    uint64_t   resource;
    uint64_t   bound_space;
    uint64_t   bound_vaddr;   /* of a pin, which is bound nowhere: the task it was made for */
};

struct exo_cap_info {
    cap_id_t   id;
    exo_task_t owner;
    uint16_t   type;
    uint16_t   rights;
    uint64_t   resource;
    uint64_t   bound_vaddr;
};
_Static_assert(sizeof(struct exo_cap_info) == 32, "copied to user programs: no padding");

/* Room: how many more capabilities a task may come to hold. Every capability is on the
 * count of one task, and a task's room is what its spawner gave it out of its own, so that
 * the table cannot be used up by one task, or filled for another from outside. A
 * capability is on its owner's count, with three exceptions: a reply capability is on
 * the count of the task it answers to, wherever it is held, so that a client pays for
 * its own requests; a pin is on the count of the task whose request pinned the frame;
 * and what the kernel holds for itself, with a synchronous call's reply right (one for
 * each task that waits in a call), is on nobody's and comes out of EXO_KERNEL_CAPS. */
#define EXO_KERNEL_CAPS  128
#define EXO_CAP_ACCOUNTS 16   /* one for each task there can be */

void exo_cap_init(void);
/* A count for `task`, with no room yet. False if it has one, or sixteen tasks do. */
bool exo_cap_account_open(exo_task_t task);
/* `count` of `from`'s room becomes `to`'s. From 0, it is taken from what no task has
 * been given yet: everything but EXO_KERNEL_CAPS, at boot. False, and nothing moved, if
 * `from` has less or either has no count. */
bool exo_cap_room_give(exo_task_t from, exo_task_t to, uint32_t count);
/* The room `task` has; of 0, what no task has been given. */
uint32_t exo_cap_room(exo_task_t task);
/* `task` is gone and its capabilities are revoked: its room, and the pins its requests
 * still hold, pass to `heir` (to nobody's count if `heir` has none). */
void exo_cap_account_close(exo_task_t task, exo_task_t heir);
cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights);
const struct exo_cap *exo_cap_lookup(exo_task_t caller, cap_id_t id, uint16_t req_rights);
/* Who holds capability `id`, if it exists and is of `type`; 0 if not. For a resource that
 * goes where its capability goes, as a time slice does. */
exo_task_t exo_cap_holder(cap_id_t id, enum cap_type type);
/* How often a time slice's capability has changed hands or gone. The scheduler keeps a
 * note of who holds each slice, and reads the table again only when this has moved. */
uint64_t exo_cap_time_slice_changes(void);

bool exo_cap_bind_page(exo_task_t caller, cap_id_t id, uint64_t target_space,
                       uint64_t vaddr, uint16_t map_rights);
bool exo_cap_unbind_page(exo_task_t caller, cap_id_t id);
/* A page of a new task's image: the caller's frame, which it has mapped nowhere, becomes
 * `child`'s, mapped at `vaddr` of its address space, with `map_rights` and no more. It is
 * on the child's count from then on and off the caller's. All of it or nothing: false if
 * the caller may not give the frame away or has not those rights, if the child has no
 * room, or if something is mapped there. */
bool exo_cap_place(exo_task_t caller, cap_id_t id, exo_task_t child, uint64_t child_space,
                   uint64_t vaddr, uint16_t map_rights);
bool exo_cap_grant(exo_task_t caller, cap_id_t id, exo_task_t new_owner, uint16_t new_rights);
bool exo_cap_revoke(exo_task_t caller, cap_id_t id);
cap_id_t exo_cap_dup(exo_task_t caller, cap_id_t id, exo_task_t new_owner, uint16_t new_rights);
/* Called under the kernel lock. The returned kernel-owned reference must be
 * retained until the device can no longer access the frame. */
cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t vaddr,
                               size_t length, bool device_writes, uint64_t *phys_addr);
bool exo_cap_unpin_dma_frame(cap_id_t pin);

struct exo_dma_segment {
    cap_id_t pin;
    uint64_t phys_addr;
    size_t length;
};

enum exo_dma_pin_result {
    EXO_DMA_PIN_OK,
    EXO_DMA_PIN_INVALID,
    EXO_DMA_PIN_CLEANUP_FAILED,
};

/* Hold the kernel lock and provide an empty output array. Segments may be
 * unaligned and do not imply any device-specific DMA constraints. On cleanup
 * failure, *count describes pins still held; retain and retry releasing them. */
enum exo_dma_pin_result exo_cap_pin_dma_range(exo_task_t owner, uint64_t space,
                                             uint64_t vaddr, size_t length,
                                             bool device_writes,
                                             struct exo_dma_segment *segments,
                                             size_t capacity, size_t *count);
bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count);
bool exo_cap_resource_in_use(enum cap_type type, uint64_t resource);
/* The capabilities of `type` that `owner` holds with the right to write, one resource at
 * a time: for telling the other end of a notification or doorbell that its writer is
 * gone. Start with *cursor = 0; false when none is left. */
bool exo_cap_next_writable(enum cap_type type, exo_task_t owner, size_t *cursor,
                           uint64_t *resource);

size_t exo_cap_revoke_by_owner(exo_task_t owner);
/* SYS_CAPS, one capability at a time: describe the first capability at or after table
 * slot *slot that the caller may see (every one if privileged, otherwise its own) and
 * move *slot past it. False when none is left. Start with *slot = 0. */
bool exo_cap_next_info(exo_task_t caller, bool privileged, size_t *slot, struct exo_cap_info *out);

#endif /* !_EXO_CAP_H_ */
