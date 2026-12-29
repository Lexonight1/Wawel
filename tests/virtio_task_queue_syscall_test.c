/* Host test of the syscalls a task makes on a virtio device it drives
 * (adapters/virtio/virtio_task_queue_syscall.c): which capability they need, what they
 * read from the task and when, and what they pass on. The queue itself is a stand-in
 * that records what it was asked; its own test is virtio_task_queue_test.c. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../adapters/virtio/virtio_task_queue_syscall.c"
#include "test_frame_arch.h"

enum { TASK = 7, SPACE = 0x5000, QUEUE_CAP = 0x10001, READ_ONLY_CAP = 0x10002, MMIO_CAP = 0x10003,
       OTHERS_CAP = 0x10004 };
#define TRANSPORT 0x0A003200ULL

static const struct exo_cap caps[] = {
    {.id = QUEUE_CAP, .owner = TASK, .type = CAP_DEVICE_QUEUE, .rights = CAP_RIGHT_WRITE, .resource = TRANSPORT},
    {.id = READ_ONLY_CAP, .owner = TASK, .type = CAP_DEVICE_QUEUE, .rights = CAP_RIGHT_READ, .resource = TRANSPORT},
    {.id = MMIO_CAP, .owner = TASK, .type = CAP_MMIO, .rights = CAP_RIGHT_ALL, .resource = TRANSPORT},
    {.id = OTHERS_CAP, .owner = TASK + 1, .type = CAP_DEVICE_QUEUE, .rights = CAP_RIGHT_ALL, .resource = TRANSPORT},
};
const struct exo_cap *exo_cap_lookup(exo_task_t caller, cap_id_t id, uint16_t rights) {
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++)
        if (caps[i].id == id && caps[i].owner == caller && (caps[i].rights & rights) == rights) return &caps[i];
    return 0;
}
uint64_t mmu_current_space(void) { return SPACE; }

/* The task's memory: what it may read and what it may write, by address. */
static struct exo_queue_request user_request;
static struct exo_queue_done user_done;
static uint8_t user_bytes[EXO_QUEUE_COPY_MAX + 16];
static bool request_readable, bytes_readable, done_writable;
static unsigned validated;
bool exo_validate_user_buffer(uint64_t space, uint64_t addr, size_t len, bool write) {
    assert(space == SPACE && len);
    validated++;
    if (addr == (uintptr_t)&user_request) return !write && len == sizeof(user_request) && request_readable;
    if (addr == (uintptr_t)user_bytes) return !write && len <= sizeof(user_bytes) && bytes_readable;
    if (addr == (uintptr_t)&user_done) return write && len == sizeof(user_done) && done_writable;
    return false;
}

/* The queue: what it was last asked, and what it answers. */
static struct {
    const char *call;
    exo_task_t owner;
    uint64_t space, transport;
    uint32_t a, b;
    bool write;
    uint8_t value;
    struct exo_queue_request request;
    bool had_copy;
    uint8_t copied[EXO_QUEUE_COPY_MAX];
} asked;
static int answer;
static unsigned calls;
static void note(const char *call, exo_task_t owner, uint64_t transport) {
    memset(&asked, 0, sizeof(asked));
    asked.call = call;
    asked.owner = owner;
    asked.transport = transport;
    calls++;
}
int virtio_task_queue_begin(exo_task_t owner, uint64_t transport, uint32_t device_id, uint32_t queue_index) {
    note("begin", owner, transport);
    asked.a = device_id;
    asked.b = queue_index;
    return answer;
}
int virtio_task_queue_config(exo_task_t owner, uint64_t transport, uint32_t offset, bool write, uint8_t value) {
    note("config", owner, transport);
    asked.a = offset;
    asked.write = write;
    asked.value = value;
    return answer;
}
int virtio_task_queue_go(exo_task_t owner, uint64_t transport) {
    note("go", owner, transport);
    return answer;
}
int virtio_task_queue_submit(exo_task_t owner, uint64_t space, uint64_t transport,
                             const struct exo_queue_request *request, const uint8_t *copied) {
    note("submit", owner, transport);
    asked.space = space;
    asked.request = *request;
    asked.had_copy = copied != 0;
    /* The task may change its memory now: what was passed on is a copy, and stays. */
    assert((const void *)request != (const void *)&user_request && (const void *)copied != (const void *)user_bytes);
    if (copied) memcpy(asked.copied, copied, request->buffers[0].length);
    memset(&user_request, 0xFF, sizeof(user_request));
    memset(user_bytes, 0xFF, sizeof(user_bytes));
    return answer;
}
int virtio_task_queue_take(exo_task_t owner, uint64_t transport, struct exo_queue_done *done) {
    note("take", owner, transport);
    if (answer == 1) *done = (struct exo_queue_done){41, 4096};
    return answer;
}
int virtio_task_queue_end(exo_task_t owner, uint64_t transport) {
    note("end", owner, transport);
    return answer;
}

static int64_t call(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    struct trapframe frame = test_syscall_frame(number, arg0, arg1, arg2, arg3);
    assert(virtio_task_queue_syscall(TASK, number, &frame));
    return (int64_t)test_syscall_result(&frame);
}
static bool was(const char *name) {
    return asked.call && strcmp(asked.call, name) == 0 && asked.owner == TASK && asked.transport == TRANSPORT;
}

/* The six numbers are claimed and no other; each needs the caller's own capability for
 * a device's queue, with the right to write, and without it nothing is asked of a queue. */
static void test_whose_call(void) {
    struct trapframe frame = test_syscall_frame(SYS_QUEUE_BEGIN - 1, QUEUE_CAP, 0, 0, 0);
    assert(!virtio_task_queue_syscall(TASK, SYS_QUEUE_BEGIN - 1, &frame));
    assert(!virtio_task_queue_syscall(TASK, SYS_QUEUE_END + 1, &frame));
    assert(!virtio_task_queue_syscall(TASK, SYS_IRQ_DONE, &frame) && !virtio_task_queue_syscall(TASK, 0, &frame));
    request_readable = bytes_readable = done_writable = true;
    for (uint64_t number = SYS_QUEUE_BEGIN; number <= SYS_QUEUE_END; number++) {
        calls = 0;
        assert(call(number, READ_ONLY_CAP, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EINVAL); /* without the right to write */
        assert(call(number, MMIO_CAP, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EINVAL);      /* the registers are no queue */
        assert(call(number, OTHERS_CAP, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EINVAL);    /* someone else's */
        assert(call(number, 0, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EINVAL);
        assert(calls == 0);
    }
}

/* The calls that pass numbers: passed as they are, and a number too large for its place
 * is refused, not cut down to one that fits. The queue's answer is the call's. */
static void test_numbers(void) {
    answer = 64;
    assert(call(SYS_QUEUE_BEGIN, QUEUE_CAP, 18, 1, 0) == 64 && was("begin") && asked.a == 18 && asked.b == 1);
    answer = EXO_QUEUE_EIO;
    assert(call(SYS_QUEUE_BEGIN, QUEUE_CAP, 18, 0, 0) == EXO_QUEUE_EIO);
    calls = 0;
    assert(call(SYS_QUEUE_BEGIN, QUEUE_CAP, 1ULL << 32 | 18, 0, 0) == EXO_QUEUE_EINVAL);
    assert(call(SYS_QUEUE_BEGIN, QUEUE_CAP, 18, 1ULL << 32, 0) == EXO_QUEUE_EINVAL && calls == 0);

    answer = 0x5A;
    assert(call(SYS_QUEUE_CONFIG, QUEUE_CAP, 255, 0, 0) == 0x5A && was("config") && asked.a == 255 && !asked.write);
    answer = 0;
    assert(call(SYS_QUEUE_CONFIG, QUEUE_CAP, 8, 1, 0xC3) == 0 && was("config") && asked.a == 8 && asked.write &&
           asked.value == 0xC3);
    calls = 0;
    assert(call(SYS_QUEUE_CONFIG, QUEUE_CAP, 1ULL << 32, 0, 0) == EXO_QUEUE_EINVAL);   /* an offset cut down would be 0 */
    assert(call(SYS_QUEUE_CONFIG, QUEUE_CAP, 0, 2, 0) == EXO_QUEUE_EINVAL);            /* neither a read nor a write */
    assert(call(SYS_QUEUE_CONFIG, QUEUE_CAP, 0, 1, 0x100) == EXO_QUEUE_EINVAL && calls == 0); /* more than a byte */

    answer = 0;
    assert(call(SYS_QUEUE_GO, QUEUE_CAP, 0, 0, 0) == 0 && was("go"));
    assert(call(SYS_QUEUE_END, QUEUE_CAP, 0, 0, 0) == 0 && was("end"));
    answer = EXO_QUEUE_EINVAL;
    assert(call(SYS_QUEUE_GO, QUEUE_CAP, 0, 0, 0) == EXO_QUEUE_EINVAL && call(SYS_QUEUE_END, QUEUE_CAP, 0, 0, 0) == EXO_QUEUE_EINVAL);
}

static void fill_request(uint32_t flags, uint32_t length) {
    memset(&user_request, 0, sizeof(user_request));
    user_request.buffer_count = 2;
    user_request.buffers[0] = (struct exo_queue_buffer){(uintptr_t)user_bytes, length, flags};
    user_request.buffers[1] = (struct exo_queue_buffer){0x40002000, 24, EXO_QUEUE_DEVICE_WRITES};
    user_request.address_count = 1;
    user_request.addresses[0] = (struct exo_queue_address){0x40010000, 8, 0};
    for (unsigned i = 0; i < sizeof(user_bytes); i++) user_bytes[i] = (uint8_t)(i * 3 + 1);
}

/* A request: read from the task once, into a copy, and passed on as that copy with the
 * task's address space; the first buffer's bytes too, if that buffer is a copied one. */
static void test_submit(void) {
    request_readable = bytes_readable = true;
    answer = 5;
    fill_request(0, 100);
    struct exo_queue_request expected = user_request;
    validated = 0;
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == 5 && was("submit"));
    assert(asked.space == SPACE && memcmp(&asked.request, &expected, sizeof(expected)) == 0 && !asked.had_copy);
    assert(validated == 1); /* a buffer that is not copied is not read here: pinning looks at it */

    fill_request(EXO_QUEUE_COPIED, EXO_QUEUE_COPY_MAX);
    expected = user_request;
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == 5 && asked.had_copy);
    assert(memcmp(&asked.request, &expected, sizeof(expected)) == 0);
    for (unsigned i = 0; i < EXO_QUEUE_COPY_MAX; i++) assert(asked.copied[i] == (uint8_t)(i * 3 + 1));
    fill_request(EXO_QUEUE_COPIED, 1);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == 5 && asked.had_copy && asked.copied[0] == 1);
    answer = EXO_QUEUE_EAGAIN;
    fill_request(0, 8);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EAGAIN);

    /* Refused before the queue is asked anything: a request the task cannot be read
     * from, a copy of no bytes or of more than a copy holds, or one whose bytes the task
     * cannot be read from. */
    answer = 5;
    calls = 0;
    request_readable = false;
    fill_request(0, 8);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, 0, 0, 0) == EXO_QUEUE_EINVAL);
    request_readable = true;
    fill_request(EXO_QUEUE_COPIED, 0);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL);
    fill_request(EXO_QUEUE_COPIED, EXO_QUEUE_COPY_MAX + 1);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL);
    fill_request(EXO_QUEUE_COPIED, UINT32_MAX);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL);
    bytes_readable = false;
    fill_request(EXO_QUEUE_COPIED, 8);
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL);
    assert(calls == 0);
    bytes_readable = true;
    /* A request of no buffers has no first buffer to copy: it is the queue's to refuse. */
    fill_request(EXO_QUEUE_COPIED, 8);
    user_request.buffer_count = 0;
    answer = EXO_QUEUE_EINVAL;
    assert(call(SYS_QUEUE_SUBMIT, QUEUE_CAP, (uintptr_t)&user_request, 0, 0) == EXO_QUEUE_EINVAL && !asked.had_copy);
}

/* Taking: what came back is written to the task only if something did, and only where
 * the task may write. */
static void test_take(void) {
    done_writable = true;
    answer = 1;
    user_done = (struct exo_queue_done){0, 0};
    assert(call(SYS_QUEUE_TAKE, QUEUE_CAP, (uintptr_t)&user_done, 0, 0) == 1 && was("take"));
    assert(user_done.request == 41 && user_done.written == 4096);
    user_done = (struct exo_queue_done){9, 9};
    answer = 0;
    assert(call(SYS_QUEUE_TAKE, QUEUE_CAP, (uintptr_t)&user_done, 0, 0) == 0 && user_done.request == 9);
    answer = EXO_QUEUE_EIO;
    assert(call(SYS_QUEUE_TAKE, QUEUE_CAP, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EIO && user_done.request == 9);
    /* Nowhere to write it: nothing is taken, so that nothing taken is lost. */
    done_writable = false;
    answer = 1;
    calls = 0;
    assert(call(SYS_QUEUE_TAKE, QUEUE_CAP, (uintptr_t)&user_done, 0, 0) == EXO_QUEUE_EINVAL);
    assert(call(SYS_QUEUE_TAKE, QUEUE_CAP, 0, 0, 0) == EXO_QUEUE_EINVAL && calls == 0 && user_done.request == 9);
}

int main(void) {
    test_whose_call();
    test_numbers();
    test_submit();
    test_take();
    puts("virtio task queue syscall tests passed");
    return 0;
}
