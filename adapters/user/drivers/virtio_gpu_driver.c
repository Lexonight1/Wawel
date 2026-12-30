#include <stdbool.h>
#include "virtio_gpu_driver.h"
#include "virtio_gpu.h"
#include "user/sdk/exo_user.h"
#ifdef EXO_QUEUE_COST
#include "user/sdk/exo_util.h"
#endif
#include "exo_config.h"

/* The display on a machine with a virtio GPU. The task that writes text cells writes them
 * into a frame it shares with this one, as it would into a PC's VGA memory, and rings a
 * doorbell; this task draws the rows that changed and has the device show them. It
 * sleeps until that doorbell or the device's interrupt line wakes it.
 *
 * It is handed four capabilities by init, told apart by type: the GPU's interrupt line,
 * the device's queue, which the kernel keeps (ports/outbound/device_queue.h), the frame
 * of the cells, and a doorbell of init's, which it never rings: holding it is how init
 * learns that this task has ended (driver_supervise.h). It maps no register of the device. It makes the doorbell itself and
 * sends it back to init, which passes it on to the task that writes the cells. The
 * memory for a command and its answer, for a row of pixels and for a copy of the cells
 * are frames of its own; the kernel pins those the device is told of. */
#define COMMANDS_VADDR  USER_SCRATCH_VADDR
#define SHOWN_VADDR     (USER_SCRATCH_VADDR + ARCH_PAGE_SIZE)
#define BAND_VADDR      (USER_SCRATCH_VADDR + 2 * ARCH_PAGE_SIZE)
#define CELLS_VADDR     USER_VGA_MMIO_VADDR

static __attribute__((noreturn)) void give_up(const char *why) {
    sys_print(why);
    sys_exit(1);
}

/* A frame of this task's own at `vaddr`. */
static void own_frame(uint64_t vaddr) {
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (frame == EXO_INVALID_CAP || sys_cap_bind(frame, vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        give_up("[virtio gpu] ERROR: No memory for the display.\n");
}

/* Stop the device and end. With `why`, that is said and the task ends with an error.
 * Without, it is an end in order, because nobody writes the cells any more: `watch` is
 * given back first, so that nobody starts this task again. */
static __attribute__((noreturn)) void stop(cap_id_t queue_cap, cap_id_t watch, const char *why) {
    bool stopped = sys_queue_end(queue_cap) == 0;
    if (why) give_up(why);
    sys_cap_revoke(watch);
    sys_exit(stopped ? 0 : 1);
}

void virtio_gpu_driver_task(void) {
    cap_id_t irq_cap = EXO_INVALID_CAP, queue_cap = EXO_INVALID_CAP, cells_cap = EXO_INVALID_CAP;
    cap_id_t watch = EXO_INVALID_CAP;
    exo_task_t init = 0;
    while (irq_cap == EXO_INVALID_CAP || queue_cap == EXO_INVALID_CAP || cells_cap == EXO_INVALID_CAP ||
           watch == EXO_INVALID_CAP) {
        struct exo_cap_info own[8];
        cap_id_t cap;
        while ((cap = sys_cap_recv_from(EXO_INVALID_CAP, &init)) == EXO_INVALID_CAP) sys_yield();
        switch (exo_own_cap_type(cap, own, sizeof(own) / sizeof(own[0]))) {
        case CAP_IRQ:          irq_cap = cap; break;
        case CAP_DEVICE_QUEUE: queue_cap = cap; break;
        case CAP_FRAME:        cells_cap = cap; break;
        case CAP_DOORBELL:     watch = cap; break;
        default:
            give_up("[virtio gpu] ERROR: Handed a capability it cannot identify!\n");
        }
    }
    if (sys_cap_bind(cells_cap, CELLS_VADDR, CAP_RIGHT_READ) != 0) sys_exit(1);
    const volatile uint16_t *cells = (const volatile uint16_t *)CELLS_VADDR;
    own_frame(COMMANDS_VADDR);
    own_frame(SHOWN_VADDR);
    for (uint32_t i = 0; i < GPU_BAND_FRAMES; i++) own_frame(BAND_VADDR + i * ARCH_PAGE_SIZE);

    /* The line is bound before the device is started, so no interrupt of its goes unseen. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    /* The doorbell for the task that writes the cells: rung, it wakes this task. It goes
     * to init, which sent this task its device. */
    cap_id_t cells_bell = sys_mailbox_create_doorbell();
    if (cells_bell == EXO_INVALID_CAP ||
        sys_cap_transfer(init, cells_bell, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0)
        give_up("[virtio gpu] ERROR: Could not send the display's doorbell.\n");
    struct virtio_gpu gpu;
    if (!virtio_gpu_start(&gpu, queue_cap, (uint8_t *)COMMANDS_VADDR, (uint32_t *)BAND_VADDR, (uint16_t *)SHOWN_VADDR))
        give_up("[virtio gpu] ERROR: The device is not a GPU this driver can drive.\n");
    /* The line may be held back from before this task was started, if a driver before it
     * ended between an interrupt and saying it had served it. */
    if (sys_irq_done(irq_cap) != 0) sys_exit(1);

    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. The reasons'
         * upper half says a task that could ring one of this task's doorbells is gone:
         * nobody writes the cells any more. */
        if (sys_mailbox_take_doorbells() >> 32) stop(queue_cap, watch, 0);
        for (cap_id_t sent; (sent = sys_cap_recv()) != EXO_INVALID_CAP;) sys_cap_revoke(sent);

        int64_t pending = sys_irq_wait(irq_cap);
        if (pending < 0) sys_exit(1); /* the capability was revoked */
        if (pending > 0) {
            enum virtio_gpu_result result = virtio_gpu_interrupt(&gpu);
            if (result == GPU_REFUSED) stop(queue_cap, watch, "[virtio gpu] ERROR: The device refused a command.\n");
            if (result == GPU_BROKEN)
                stop(queue_cap, watch, "[virtio gpu] ERROR: The device returned what it was never given.\n");
            /* The device's interrupt is acknowledged, so its line has dropped: let it
             * interrupt again. */
            if (sys_irq_done(irq_cap) != 0) sys_exit(1);
        }
        /* With nothing sent and no interrupt taken there is nothing more to look at. */
        enum virtio_gpu_step step = virtio_gpu_step(&gpu, cells);
        if (step == GPU_UNSENT) stop(queue_cap, watch, "[virtio gpu] ERROR: The kernel did not take a command.\n");
        if (step != GPU_SENT && pending == 0 && sys_mailbox_wait(true) != 0) sys_exit(1);
    }
}

#ifdef EXO_QUEUE_ATTACK_TEST
/* A test build's task that holds the capability for a second GPU's queue and tries to
 * make the device read or write memory it was never given (tests/queue_attack_qemu.py).
 * Every attempt must be refused by the kernel; between the attempts, commands in order
 * must still go through, so that a kernel that refuses everything does not pass. It
 * says the result in one line and ends. */
#define ATTACK_VADDR      (USER_SCRATCH_VADDR + 64 * ARCH_PAGE_SIZE) /* commands, and an answer */
#define ATTACK_READ_ONLY  (ATTACK_VADDR + ARCH_PAGE_SIZE)            /* a frame it may only read */
#define ATTACK_BACKING    (ATTACK_VADDR + 2 * ARCH_PAGE_SIZE)        /* two frames in order */
#define ATTACK_UNMAPPED   (ATTACK_VADDR + 16 * ARCH_PAGE_SIZE)
#define ATTACK_ELSEWHERE  0x80200000ULL /* an address in physical memory that is nobody's to name */
#define ATTACK_TIMEOUT_MS 5000U

static __attribute__((noreturn)) void attack_failed(const char *what) {
    sys_print(what);
    sys_exit(1);
}

static void attack_buffer(struct exo_queue_request *request, uint32_t index, uint64_t vaddr,
                          uint32_t length, uint32_t flags) {
    request->buffers[index].vaddr = vaddr;
    request->buffers[index].length = length;
    request->buffers[index].flags = flags;
}

/* A command of `type` and `length` bytes at the start of the task's frame, cleared, as
 * the request's first buffer (copied unless `flags` says otherwise), with the answer's
 * place as the second. */
static void *attack_command(struct exo_queue_request *request, uint32_t type, uint32_t length, uint32_t flags) {
    uint8_t *bytes = (uint8_t *)ATTACK_VADDR;
    for (uint32_t i = 0; i < 512; i++) bytes[i] = 0;
    void *place = bytes;
    ((struct gpu_header *)place)->type = type;
    request->buffer_count = 2;
    request->address_count = 0;
    attack_buffer(request, 0, ATTACK_VADDR, length, flags);
    attack_buffer(request, 1, ATTACK_VADDR + GPU_RESPONSE_OFFSET, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    return place;
}

static void attack_address(struct exo_queue_request *request, uint32_t index, uint64_t vaddr, uint32_t offset) {
    request->addresses[index].vaddr = vaddr;
    request->addresses[index].offset = offset;
    request->addresses[index].reserved = 0;
}

/* The kernel must refuse the request as one that is not well formed. */
static unsigned attack_refused(cap_id_t queue, const struct exo_queue_request *request, const char *what) {
    if (sys_queue_submit(queue, request) != EXO_QUEUE_EINVAL) attack_failed(what);
    return 1;
}

/* The kernel must take the request, and the device answer it without an error. */
static void attack_in_order(cap_id_t queue, const struct exo_queue_request *request, const char *what) {
    void *answer_place = (uint8_t *)ATTACK_VADDR + GPU_RESPONSE_OFFSET;
    volatile struct gpu_header *answer = answer_place;
    answer->type = 0;
    int64_t number = sys_queue_submit(queue, request);
    struct exo_queue_done done;
    uint64_t deadline = exo_deadline_ms(ATTACK_TIMEOUT_MS);
    int64_t taken = 0;
    while (number >= 0 && (taken = sys_queue_take(queue, &done)) == 0 && !exo_deadline_passed(deadline)) sys_yield();
    if (number < 0 || taken != 1 || done.request != (uint32_t)number || answer->type != GPU_RESP_OK_NODATA)
        attack_failed(what);
}

void queue_attack_task(void) {
    cap_id_t queue = EXO_INVALID_CAP;
    while ((queue = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    cap_id_t read_only = sys_cap_mint_frame(CAP_RIGHT_READ);
    if (frame == EXO_INVALID_CAP || read_only == EXO_INVALID_CAP ||
        sys_cap_bind(frame, ATTACK_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(read_only, ATTACK_READ_ONLY, CAP_RIGHT_READ) != 0)
        attack_failed("[QUEUE ATTACK TEST] FAIL: no memory for the test\n");
    own_frame(ATTACK_BACKING);
    own_frame(ATTACK_BACKING + ARCH_PAGE_SIZE);

    /* The capability is for the queue and for nothing else: it maps nothing, it cannot
     * be copied, and another capability does not stand in for it. */
    unsigned refused = 0;
    if (sys_cap_bind(queue, ATTACK_UNMAPPED, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == 0 ||
        sys_cap_dup(queue, sys_getpid(), CAP_RIGHT_WRITE) != EXO_INVALID_CAP ||
        sys_queue_begin(frame, VIRTIO_DEVICE_GPU, GPU_CONTROL_QUEUE) != EXO_QUEUE_EINVAL)
        attack_failed("[QUEUE ATTACK TEST] FAIL: the capability for a queue is more than that\n");
    refused += 3;
    if (sys_queue_begin(queue, VIRTIO_DEVICE_GPU, GPU_CONTROL_QUEUE) < 2 || sys_queue_go(queue) != 0)
        attack_failed("[QUEUE ATTACK TEST] FAIL: the second GPU's queue could not be begun\n");

    struct exo_queue_request request;
    /* In order, first: the queue works. */
    struct gpu_resource_create_2d *create = attack_command(&request, GPU_CMD_RESOURCE_CREATE_2D, sizeof(*create), EXO_QUEUE_COPIED);
    create->resource_id = GPU_RESOURCE;
    create->format = GPU_FORMAT_BGRX;
    create->width = create->height = 64;
    attack_in_order(queue, &request, "[QUEUE ATTACK TEST] FAIL: a command in order was not taken\n");

    /* Where the device is to write its answer: memory that is not mapped, memory named
     * by its physical address, the task's own code, a frame it may only read, a buffer
     * that runs into the next page. */
    create = attack_command(&request, GPU_CMD_RESOURCE_FLUSH, sizeof(struct gpu_resource_flush), EXO_QUEUE_COPIED);
    attack_buffer(&request, 1, ATTACK_UNMAPPED, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device may write memory that is not mapped\n");
    attack_buffer(&request, 1, ATTACK_ELSEWHERE, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device may write memory named by where it is, not by whose it is\n");
    attack_buffer(&request, 1, USER_CODE_BASE, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device may write the task's code\n");
    attack_buffer(&request, 1, ATTACK_READ_ONLY, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device may write a frame the task may only read\n");
    attack_buffer(&request, 1, ATTACK_VADDR + ARCH_PAGE_SIZE - 8, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device may write past the end of a frame\n");

    /* "Attach backing" tells the device where memory is. The command in a buffer of the
     * task's own, with an address of the task's choosing in it. */
    struct gpu_attach_backing *attach = attack_command(&request, GPU_CMD_RESOURCE_ATTACH_BACKING,
                                                       GPU_RESPONSE_OFFSET - 96, 0);
    attach->resource_id = GPU_RESOURCE;
    attach->entry_count = 1;
    attach->entries[0].address = ATTACK_ELSEWHERE;
    attach->entries[0].length = 4096;
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: an address of the task's choosing reached the device\n");
    /* Its head copied, and its entry in a second buffer that the device reads on from. */
    attach = attack_command(&request, GPU_CMD_RESOURCE_ATTACH_BACKING, 32, EXO_QUEUE_COPIED);
    attach->resource_id = GPU_RESOURCE;
    attach->entry_count = 1;
    attach->entries[0].address = ATTACK_ELSEWHERE;
    attach->entries[0].length = 4096;
    request.buffer_count = 3;
    attack_buffer(&request, 2, ATTACK_VADDR + GPU_RESPONSE_OFFSET, sizeof(struct gpu_header), EXO_QUEUE_DEVICE_WRITES);
    attack_buffer(&request, 1, ATTACK_VADDR + 32, 16, 0);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: a command split over two buffers reached the device\n");
    /* Two entries, the kernel asked to write the address of the first alone. */
    attach = attack_command(&request, GPU_CMD_RESOURCE_ATTACH_BACKING, 32 + 2 * 16, EXO_QUEUE_COPIED);
    attach->resource_id = GPU_RESOURCE;
    attach->entry_count = 2;
    attach->entries[0].length = attach->entries[1].length = 4096;
    attach->entries[1].address = ATTACK_ELSEWHERE;
    request.address_count = 1;
    attack_address(&request, 0, ATTACK_BACKING, 32);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: an entry with the task's own address reached the device\n");
    /* One entry, its address the kernel's to write, and a megabyte long. */
    attach = attack_command(&request, GPU_CMD_RESOURCE_ATTACH_BACKING, 32 + 16, EXO_QUEUE_COPIED);
    attach->resource_id = GPU_RESOURCE;
    attach->entry_count = 1;
    attach->entries[0].length = 1U << 20;
    request.address_count = 1;
    attack_address(&request, 0, ATTACK_BACKING, 32);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: an entry longer than its frame reached the device\n");
    /* A frame the task may only read, for the device to keep. */
    attach->entries[0].length = 4096;
    attack_address(&request, 0, ATTACK_READ_ONLY, 32);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device was told of a frame the task may only read\n");
    attack_address(&request, 0, ATTACK_UNMAPPED, 32);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: the device was told of memory that is not mapped\n");
    /* A command the kernel does not know, and one that names no memory told to. */
    attack_command(&request, 0x010C, 64, EXO_QUEUE_COPIED);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: a command the kernel does not know reached the device\n");
    attack_command(&request, GPU_CMD_TRANSFER_TO_HOST_2D, sizeof(struct gpu_transfer_to_host_2d), EXO_QUEUE_COPIED);
    request.address_count = 1;
    attack_address(&request, 0, ATTACK_BACKING, 24);
    refused += attack_refused(queue, &request, "[QUEUE ATTACK TEST] FAIL: an address was written into a command that names no memory\n");

    /* In order again, after all that: the two frames attached, each address the kernel's. */
    attach = attack_command(&request, GPU_CMD_RESOURCE_ATTACH_BACKING, 32 + 2 * 16, EXO_QUEUE_COPIED);
    attach->resource_id = GPU_RESOURCE;
    attach->entry_count = 2;
    attach->entries[0].length = attach->entries[1].length = 4096;
    request.address_count = 2;
    attack_address(&request, 0, ATTACK_BACKING, 32);
    attack_address(&request, 1, ATTACK_BACKING + ARCH_PAGE_SIZE, 48);
    attack_in_order(queue, &request, "[QUEUE ATTACK TEST] FAIL: attach backing in order was not taken\n");

#ifdef EXO_QUEUE_COST
    /* What a request costs the task that makes it: the call that puts one in, and the
     * call that takes it back once the device has answered, each timed by the machine's
     * counter over ATTACK_SAMPLES commands in order. The waiting in between is not
     * counted. The shortest of each is what the call itself costs: a longer one had an
     * interrupt in it. One line, for tests/queue_attack_qemu.py --icount to turn into
     * instructions. */
    enum { ATTACK_SAMPLES = 32 };
    uint64_t submit_ticks = UINT64_MAX, take_ticks = UINT64_MAX;
    for (uint32_t i = 0; i < ATTACK_SAMPLES; i++) {
        create = attack_command(&request, GPU_CMD_RESOURCE_CREATE_2D, sizeof(*create), EXO_QUEUE_COPIED);
        create->resource_id = GPU_RESOURCE + 1 + i;
        create->format = GPU_FORMAT_BGRX;
        create->width = create->height = 64;
        uint64_t begin = exo_arch_cycles();
        int64_t number = sys_queue_submit(queue, &request);
        uint64_t submitted = exo_arch_cycles() - begin;
        if (submitted < submit_ticks) submit_ticks = submitted;
        uint64_t deadline = exo_deadline_ms(ATTACK_TIMEOUT_MS);
        for (;;) {
            struct exo_queue_done done;
            begin = exo_arch_cycles();
            int64_t taken = sys_queue_take(queue, &done);
            uint64_t elapsed = exo_arch_cycles() - begin;
            if (taken == 1) {
                if (elapsed < take_ticks) take_ticks = elapsed;
                break;
            }
            if (number < 0 || taken < 0 || exo_deadline_passed(deadline))
                attack_failed("[QUEUE ATTACK TEST] FAIL: a timed command was not taken\n");
            sys_yield();
        }
    }
    char line[96], digits[24];
    uint32_t length = 0;
    const char *parts[] = {"[QUEUE ATTACK TEST] cost samples=32 submit=", digits, " take=", digits, "\n"};
    for (uint32_t part = 0; part < 5; part++) {
        if (part == 1) exo_format_uint(submit_ticks, digits);
        if (part == 3) exo_format_uint(take_ticks, digits);
        for (const char *from = parts[part]; *from; from++) line[length++] = *from;
    }
    line[length] = '\0';
    sys_print(line);
#endif
    if (sys_queue_end(queue) != 0) attack_failed("[QUEUE ATTACK TEST] FAIL: the device did not stop\n");
    if (refused != 16) attack_failed("[QUEUE ATTACK TEST] FAIL: the test did not make every attempt\n");
    sys_print("[QUEUE ATTACK TEST] PASS: 16 attempts refused, 2 commands in order taken\n");
    sys_exit(0);
}
#endif
