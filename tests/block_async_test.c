#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../ports/inbound/syscall_block_async.c"

static _Alignas(4096) uint8_t cq_page[4096], data_page[4096];
static struct block_irq_req *queued[BLOCK_GLOBAL_POOL_SLOTS];
static unsigned queued_count, unpinned_data, unpinned_cq, revoked, rings;
static int submit_status;
static bool enabled;
static struct exo_cap disk = {
    .id = 1, .owner = 7, .type = CAP_DISK, .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE,
};
static struct exo_cap bell = {
    .id = 2, .owner = 7, .type = CAP_DOORBELL, .rights = CAP_RIGHT_WRITE,
    .resource = ((uint64_t)7 << 32) | 2,
};

bool block_irq_enabled(void) { return enabled; }
int block_submit_irq(struct block_irq_req *req) {
    if (submit_status != BLOCK_OK) return submit_status;
    assert(queued_count < BLOCK_GLOBAL_POOL_SLOTS);
    queued[queued_count++] = req;
    return BLOCK_OK;
}
const struct exo_cap *exo_cap_lookup(exo_task_t owner, cap_id_t id, uint16_t rights) {
    const struct exo_cap *cap = id == disk.id ? &disk : id == bell.id ? &bell : 0;
    return cap && cap->owner == owner && (cap->rights & rights) == rights ? cap : 0;
}
cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    assert(owner == 0 && type == CAP_DOORBELL && resource == bell.resource &&
           rights == CAP_RIGHT_WRITE);
    return 99;
}
bool exo_cap_revoke(exo_task_t owner, cap_id_t id) {
    assert(owner == 0 && id == 99);
    revoked++;
    return true;
}
cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t addr,
                               size_t length, bool writes, uint64_t *phys) {
    assert(owner == 7 && space == 1);
    if (addr == (uintptr_t)cq_page && length == PAGE_SIZE) {
        assert(writes);
        *phys = addr;
        return 100;
    }
    if (addr == (uintptr_t)data_page && length == 512) {
        *phys = addr;
        return 101;
    }
    return EXO_INVALID_CAP;
}
bool exo_cap_unpin_dma_frame(cap_id_t pin) {
    if (pin == 100) unpinned_cq++;
    else {
        assert(pin == 101);
        unpinned_data++;
    }
    return true;
}
bool exo_notification_ring_kernel(cap_id_t cap) {
    assert(cap == 99);
    rings++;
    return true;
}
bool exo_validate_user_buffer(uint64_t space, uint64_t addr, size_t length, bool write) {
    (void)addr; (void)length;
    return space == 1 && !write;
}
void kprint(const char *text) { (void)text; }

static void reset(void) {
    memset(bindings, 0, sizeof(bindings));
    memset(requests, 0, sizeof(requests));
    memset(cq_page, 0, sizeof(cq_page));
    queued_count = unpinned_data = unpinned_cq = revoked = rings = 0;
    submit_status = BLOCK_OK;
    enabled = true;
}

int main(void) {
    reset();
    enabled = false;
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == BLOCK_ASYNC_ENOTSUP);
    enabled = true;
    disk.rights = CAP_RIGHT_READ;
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == BLOCK_ASYNC_EINVAL);
    disk.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    bell.resource = ((uint64_t)8 << 32) | 2;
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == BLOCK_ASYNC_EINVAL);
    bell.resource = ((uint64_t)7 << 32) | 2;
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page + 1, 2) == BLOCK_ASYNC_EINVAL);
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == 0);
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == BLOCK_ASYNC_EINVAL);
    struct block_cq *cq = (struct block_cq *)cq_page;
    struct user_block_req input = {
        .lba = 0, .buf_vaddr = (uintptr_t)data_page, .sector_count = 1,
    };
    input.buf_vaddr += PAGE_SIZE - 256;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.buf_vaddr = (uintptr_t)data_page;
    input.sector_count = 0;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.sector_count = 9;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.sector_count = 1;
    input.reserved = 1;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.reserved = 0;
    input.flags = 2;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.flags = BLOCK_REQ_WRITE;
    input.lba = EXOFS_BASE_LBA - 1;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.lba = EXOFS_BASE_LBA;
    disk.rights = CAP_RIGHT_READ;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    disk.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    input.flags = 0;
    input.lba = 1ULL << 28;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    input.lba = 0;
    assert(queued_count == 0 && bindings[0].producer.reserved == 0);
    for (unsigned i = 0; i < BLOCK_PER_CQ_LIMIT; i++) {
        input.caller_tag = i;
        assert(submit(7, 1, 1, (uintptr_t)&input) == 0);
    }
    /* The quota stops one queue while the pool still has room for others. */
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EAGAIN);
    assert(queued_count == BLOCK_PER_CQ_LIMIT && bindings[0].outstanding == BLOCK_PER_CQ_LIMIT &&
           bindings[0].producer.reserved == BLOCK_PER_CQ_LIMIT &&
           !requests[BLOCK_PER_CQ_LIMIT].used && BLOCK_PER_CQ_LIMIT < BLOCK_GLOBAL_POOL_SLOTS);
    for (unsigned i = 0; i < queued_count; i++)
        queued[i]->complete(queued[i]->context, BLOCK_OK);
    assert(unpinned_data == BLOCK_PER_CQ_LIMIT && rings == BLOCK_PER_CQ_LIMIT);
    for (unsigned i = 0; i < BLOCK_PER_CQ_LIMIT; i++) {
        struct block_cqe entry;
        assert(block_cq_pop(cq, &entry) == BLOCK_CQ_OK);
        assert(entry.caller_tag == i && entry.status == 0 && entry.bytes == 512);
    }
    exo_block_async_task_exit(7);
    assert(unpinned_cq == 1 && revoked == 1);

    reset();
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == 0);
    input.flags = BLOCK_REQ_WRITE;
    input.lba = EXOFS_BASE_LBA;
    assert(submit(7, 1, 1, (uintptr_t)&input) == 0);
    assert(queued[0]->data_done(queued[0]->context) && unpinned_data == 1);
    assert(((struct block_cq *)cq_page)->tail == 0);
    queued[0]->complete(queued[0]->context, BLOCK_ERR_IO);
    struct block_cqe failed;
    assert(block_cq_pop((struct block_cq *)cq_page, &failed) == BLOCK_CQ_OK &&
           failed.status == BLOCK_ASYNC_EIO && failed.bytes == 0 && unpinned_data == 1);
    exo_block_async_task_exit(7);
    assert(unpinned_cq == 1 && revoked == 1);

    reset();
    input.flags = 0;
    input.lba = 0;
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == 0);
    assert(submit(7, 1, 1, (uintptr_t)&input) == 0);
    assert(submit(7, 1, 1, (uintptr_t)&input) == 0);
    exo_block_async_task_exit(7);
    assert(!unpinned_cq && !revoked);
    queued[0]->complete(queued[0]->context, BLOCK_ERR_IO);
    assert(!unpinned_cq && !rings);
    queued[1]->complete(queued[1]->context, BLOCK_ERR_IO);
    assert(unpinned_data == 2 && unpinned_cq == 1 && revoked == 1 && !rings);
    assert(((struct block_cq *)cq_page)->tail == 0);

    reset();
    assert(bind_cq(7, 1, 1, (uintptr_t)cq_page, 2) == 0);
    submit_status = BLOCK_ERR_AGAIN;
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EAGAIN);
    assert(unpinned_data == 1 && bindings[0].producer.reserved == 0);
    submit_status = BLOCK_OK;
    assert(submit(7, 1, 1, (uintptr_t)&input) == 0);
    ((struct block_cq *)cq_page)->tail = 9;
    queued[0]->complete(queued[0]->context, BLOCK_OK);
    assert(bindings[0].failed && ((struct block_cq *)cq_page)->dropped == 1);
    assert(submit(7, 1, 1, (uintptr_t)&input) == BLOCK_ASYNC_EINVAL);
    exo_block_async_task_exit(7);
    assert(unpinned_cq == 1 && revoked == 1);
    return 0;
}
