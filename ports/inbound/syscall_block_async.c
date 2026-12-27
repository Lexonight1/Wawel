#include "syscall_internal.h"
#include "block.h"
#include "block_cq.h"
#include "console.h"
#include "exo_config.h"
#include "mm/pmm.h"
#include "sched/sched.h"

/* Every worker of a fully sharded filesystem can hold its whole quota. */
#define BLOCK_GLOBAL_POOL_SLOTS (BLOCK_PER_CQ_LIMIT * EXOFS_MAX_SHARDS)

_Static_assert(BLOCK_IRQ_QUEUE_SLOTS >= BLOCK_GLOBAL_POOL_SLOTS + MAX_TASKS,
               "IRQ backend queue cannot hold the async pool and blocking requests");

struct cq_binding {
    exo_task_t owner;
    cap_id_t cq_pin;
    cap_id_t doorbell;
    struct block_cq *cq;
    struct block_cq_producer producer;
    uint32_t outstanding;
    bool active;
    bool failed;
};

struct async_request {
    struct block_irq_req req;
    struct cq_binding *binding;
    cap_id_t data_pin;
    uint32_t tag;
    uint32_t bytes;
    bool used;
};

static struct cq_binding bindings[MAX_TASKS];
static struct async_request requests[BLOCK_GLOBAL_POOL_SLOTS];

static struct cq_binding *find_binding(exo_task_t owner) {
    for (unsigned i = 0; i < MAX_TASKS; i++)
        if (bindings[i].active && bindings[i].owner == owner) return &bindings[i];
    return 0;
}

static bool release_binding(struct cq_binding *binding) {
    if (binding->cq_pin) {
        if (!exo_cap_unpin_dma_frame(binding->cq_pin)) {
            kprint("[BLOCK CQ] Failed to release CQ pin.\n");
            return false;
        }
        binding->cq_pin = EXO_INVALID_CAP;
    }
    if (binding->doorbell) {
        if (!exo_cap_revoke(0, binding->doorbell)) {
            kprint("[BLOCK CQ] Failed to release doorbell.\n");
            return false;
        }
        binding->doorbell = EXO_INVALID_CAP;
    }
    *binding = (struct cq_binding){0};
    return true;
}

void exo_block_async_task_exit(exo_task_t owner) {
    for (unsigned i = 0; i < MAX_TASKS; i++) {
        struct cq_binding *binding = &bindings[i];
        if (binding->owner != owner || !binding->active) continue;
        binding->active = false;
        if (!binding->outstanding) release_binding(binding);
    }
}

static bool release_data(void *opaque) {
    struct async_request *request = opaque;
    if (!request->data_pin) return true;
    if (!exo_cap_unpin_dma_frame(request->data_pin)) {
        kprint("[BLOCK CQ] Failed to release data pin.\n");
        return false;
    }
    request->data_pin = EXO_INVALID_CAP;
    return true;
}

static void complete_request(void *opaque, int status) {
    struct async_request *request = opaque;
    struct cq_binding *binding = request->binding;
    if (!release_data(request)) return;
    if (binding->active) {
        struct block_cqe entry = {
            .caller_tag = request->tag,
            .status = status == BLOCK_OK ? 0 : BLOCK_ASYNC_EIO,
            .bytes = status == BLOCK_OK ? request->bytes : 0,
        };
        if (binding->failed ||
            block_cq_publish(binding->cq, &binding->producer, entry) != BLOCK_CQ_OK) {
            binding->failed = true;
            if (block_cq_cancel(&binding->producer) != BLOCK_CQ_OK)
                kprint("[BLOCK CQ] Invalid reservation state.\n");
            __atomic_fetch_add(&binding->cq->dropped, 1, __ATOMIC_RELAXED);
            kprint("[BLOCK CQ] Invalid completion ring.\n");
        }
        if (!exo_notification_ring_kernel(binding->doorbell))
            kprint("[BLOCK CQ] Failed to ring completion doorbell.\n");
    } else if (block_cq_cancel(&binding->producer) != BLOCK_CQ_OK) {
        kprint("[BLOCK CQ] Invalid exit reservation state.\n");
    }
    binding->outstanding--;
    *request = (struct async_request){0};
    if (!binding->active && !binding->outstanding) release_binding(binding);
}

static int bind_cq(exo_task_t caller, uint64_t space, cap_id_t disk,
                   uint64_t address, cap_id_t doorbell) {
    if (!block_irq_enabled()) return BLOCK_ASYNC_ENOTSUP;
    const struct exo_cap *disk_cap = exo_cap_lookup(caller, disk, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    const struct exo_cap *bell_cap = exo_cap_lookup(caller, doorbell, CAP_RIGHT_WRITE);
    if (!disk_cap || disk_cap->type != CAP_DISK || !bell_cap || bell_cap->type != CAP_DOORBELL ||
        (exo_task_t)(bell_cap->resource >> 32) != caller || (uint32_t)bell_cap->resource >= 32 ||
        (address & (PAGE_SIZE - 1)) || find_binding(caller)) return BLOCK_ASYNC_EINVAL;

    struct cq_binding *binding = 0;
    for (unsigned i = 0; i < MAX_TASKS; i++) {
        if (!bindings[i].owner) {
            binding = &bindings[i];
            break;
        }
    }
    if (!binding) return BLOCK_ASYNC_EAGAIN;
    uint64_t phys;
    cap_id_t pin = exo_cap_pin_dma_frame(caller, space, address, PAGE_SIZE, true, &phys);
    if (!pin) return BLOCK_ASYNC_EINVAL;
    cap_id_t kernel_bell = exo_cap_mint(0, CAP_DOORBELL, bell_cap->resource, CAP_RIGHT_WRITE);
    if (!kernel_bell) {
        if (!exo_cap_unpin_dma_frame(pin))
            kprint("[BLOCK CQ] Failed to roll back CQ pin.\n");
        return BLOCK_ASYNC_EAGAIN;
    }
    *binding = (struct cq_binding){
        .owner = caller, .cq_pin = pin, .doorbell = kernel_bell,
        .cq = arch_phys_ptr(phys), .active = true,
    };
    block_cq_init(binding->cq, &binding->producer);
    return 0;
}

static int submit(exo_task_t caller, uint64_t space, cap_id_t disk, uint64_t address) {
    if (!block_irq_enabled()) return BLOCK_ASYNC_ENOTSUP;
    struct cq_binding *binding = find_binding(caller);
    if (!binding || binding->failed ||
        !exo_validate_user_buffer(space, address, sizeof(struct user_block_req), false))
        return BLOCK_ASYNC_EINVAL;
    struct user_block_req input;
    exo_copy_from_user(&input, address, sizeof(input));
    bool write = (input.flags & BLOCK_REQ_WRITE) != 0;
    const struct exo_cap *disk_cap =
        exo_cap_lookup(caller, disk, write ? CAP_RIGHT_WRITE : CAP_RIGHT_READ);
    if (!disk_cap || disk_cap->type != CAP_DISK || input.reserved ||
        (input.flags & ~BLOCK_REQ_WRITE) || !input.sector_count || input.sector_count > 8 ||
        input.sector_count * SECTOR_SIZE > PAGE_SIZE - (input.buf_vaddr & (PAGE_SIZE - 1)))
        return BLOCK_ASYNC_EINVAL;
    if (write && (input.lba < EXOFS_BASE_LBA || input.lba >= EXOFS_END_LBA ||
                  input.sector_count > EXOFS_END_LBA - input.lba)) return BLOCK_ASYNC_EINVAL;
    if (!write && (input.lba >= (1ULL << 28) ||
                   input.sector_count > (1ULL << 28) - input.lba)) return BLOCK_ASYNC_EINVAL;

    if (binding->outstanding >= BLOCK_PER_CQ_LIMIT) return BLOCK_ASYNC_EAGAIN;
    struct async_request *request = 0;
    for (unsigned i = 0; i < BLOCK_GLOBAL_POOL_SLOTS; i++) {
        if (!requests[i].used) {
            request = &requests[i];
            break;
        }
    }
    if (!request) return BLOCK_ASYNC_EAGAIN;
    enum block_cq_result reserved = block_cq_reserve(binding->cq, &binding->producer);
    if (reserved != BLOCK_CQ_OK) {
        if (reserved == BLOCK_CQ_CORRUPT) {
            binding->failed = true;
            kprint("[BLOCK CQ] Invalid submission ring.\n");
        }
        return reserved == BLOCK_CQ_FULL ? BLOCK_ASYNC_EAGAIN : BLOCK_ASYNC_EINVAL;
    }
    uint64_t phys;
    uint32_t bytes = input.sector_count * SECTOR_SIZE;
    cap_id_t pin = exo_cap_pin_dma_frame(caller, space, input.buf_vaddr, bytes, !write, &phys);
    if (!pin) {
        if (block_cq_cancel(&binding->producer) != BLOCK_CQ_OK)
            kprint("[BLOCK CQ] Failed to cancel reservation.\n");
        return BLOCK_ASYNC_EINVAL;
    }
    *request = (struct async_request){
        .binding = binding, .data_pin = pin, .tag = input.caller_tag,
        .bytes = bytes, .used = true,
    };
    request->req = (struct block_irq_req){
        .lba = input.lba, .sector_count = input.sector_count, .is_write = write,
        .segment_count = 1, .segments = {{phys, bytes}},
        .data_done = release_data, .complete = complete_request, .context = request,
    };
    binding->outstanding++;
    int status = block_submit_irq(&request->req);
    if (status != BLOCK_OK) {
        if (!release_data(request)) return BLOCK_ASYNC_EIO;
        if (block_cq_cancel(&binding->producer) != BLOCK_CQ_OK)
            kprint("[BLOCK CQ] Failed to cancel reservation.\n");
        binding->outstanding--;
        *request = (struct async_request){0};
        if (status == BLOCK_ERR_AGAIN) return BLOCK_ASYNC_EAGAIN;
        if (status == BLOCK_ERR_UNSUPPORTED) return BLOCK_ASYNC_ENOTSUP;
        return status == BLOCK_ERR_IO ? BLOCK_ASYNC_EIO : BLOCK_ASYNC_EINVAL;
    }
    return 0;
}

bool exo_dispatch_block_async_syscall(exo_task_t caller, uint64_t space, uint64_t number,
                                       struct trapframe *tf) {
    if (number == SYS_BLOCK_BIND_CQ) {
        arch_syscall_return(tf, (uint64_t)(int64_t)bind_cq(caller, space,
                                                           (cap_id_t)arch_syscall_arg(tf, 0),
                                                           arch_syscall_arg(tf, 1),
                                                           (cap_id_t)arch_syscall_arg(tf, 2)));
        return true;
    }
    if (number == SYS_BLOCK_SUBMIT) {
        arch_syscall_return(tf, (uint64_t)(int64_t)submit(caller, space,
                                                          (cap_id_t)arch_syscall_arg(tf, 0),
                                                          arch_syscall_arg(tf, 1)));
        return true;
    }
    return false;
}
