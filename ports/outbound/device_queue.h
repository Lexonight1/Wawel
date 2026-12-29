#ifndef _PORTS_OUTBOUND_DEVICE_QUEUE_H_
#define _PORTS_OUTBOUND_DEVICE_QUEUE_H_

#include <stdint.h>

/* A device's queue, held by the kernel for a task that drives the device.
 *
 * Some devices are told where in memory to read and write: a request names its buffers
 * by physical address, and the device goes there, whatever is there. A task that could
 * hand such a device an address of its choosing could read and write all of memory
 * through it. So for such a device the kernel keeps the device's registers and the queue
 * the requests are put in, and no task maps either. A task that holds the capability for
 * the device's queue (CAP_DEVICE_QUEUE) asks the kernel to put a request in, and names
 * the request's memory by where it lies in its own address space; the kernel finds the
 * frame capability behind each buffer, pins the frame until the device hands the request
 * back, and writes the address the device is told itself. A device driven this way reads
 * and writes memory its driver holds, and no other.
 *
 * This is what a task passes and is given back; the calls are in the syscall list
 * (SYS_QUEUE_BEGIN and after) and in the SDK. */

#define EXO_QUEUE_BUFFERS_MAX   4U   /* buffers in one request */
#define EXO_QUEUE_ADDRESSES_MAX 16U  /* addresses the kernel writes into one copied buffer */
#define EXO_QUEUE_COPY_MAX      512U /* bytes of a copied buffer */
#define EXO_QUEUE_CONFIG_BYTES  256U /* the device's own registers, as far as a task reaches */

/* What a buffer is. Buffers the device reads come before buffers it writes. */
enum {
    /* The device writes this buffer; without the flag it reads it. */
    EXO_QUEUE_DEVICE_WRITES = 1U << 0,
    /* The first buffer only, and one the device reads: its bytes are copied into the
     * kernel's memory when the request is put in, and the device reads the copy. For a
     * request that carries addresses, which the kernel writes into the copy (below): what
     * the device is told can then be changed by nobody. */
    EXO_QUEUE_COPIED = 1U << 1,
};

/* One buffer of a request: `length` bytes of the caller's memory at `vaddr`, within one
 * page. Unless it is copied, the frame behind it stays pinned until the request comes
 * back, and must be one the caller may read, and write if the device writes it. */
struct exo_queue_buffer {
    uint64_t vaddr;
    uint32_t length;
    uint32_t flags;
};

/* An address for the kernel to write into the request's copied buffer: at `offset`
 * bytes, 64 bits, the physical address of the caller's frame mapped at `vaddr`, which
 * starts a page. The device may read and write that frame from then until it is reset,
 * so the frame stays pinned that long, and must be one the caller may write. */
struct exo_queue_address {
    uint64_t vaddr;
    uint32_t offset;
    uint32_t reserved; /* 0 */
};

struct exo_queue_request {
    uint32_t buffer_count;  /* 1 to EXO_QUEUE_BUFFERS_MAX */
    uint32_t address_count; /* 0 to EXO_QUEUE_ADDRESSES_MAX; none unless the first buffer is copied */
    struct exo_queue_buffer buffers[EXO_QUEUE_BUFFERS_MAX];
    struct exo_queue_address addresses[EXO_QUEUE_ADDRESSES_MAX];
};
_Static_assert(sizeof(struct exo_queue_request) == 8 + 16 * EXO_QUEUE_BUFFERS_MAX + 16 * EXO_QUEUE_ADDRESSES_MAX,
               "copied from user programs: no padding");

/* A request the device handed back: the number its being put in returned, and how many
 * bytes the device says it wrote. The second is the device's word. */
struct exo_queue_done {
    uint32_t request;
    uint32_t written;
};

/* What the calls answer besides a count or 0. */
#define EXO_QUEUE_EINVAL (-1) /* not the caller's queue, or a request that is not well formed */
#define EXO_QUEUE_EAGAIN (-2) /* the queue is full: take what the device has handed back */
#define EXO_QUEUE_EIO    (-3) /* the device did what no device may: end the queue */

#endif /* !_PORTS_OUTBOUND_DEVICE_QUEUE_H_ */
