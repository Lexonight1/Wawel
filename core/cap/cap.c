#include "cap.h"
#include "mm/pmm.h"
#include "mmu.h"

static struct exo_cap cap_table[EXO_MAX_CAPS];
/* A capability ID is (generation << CAP_SLOT_BITS) | slot: 16 slot bits and a 47-bit
 * generation, so the top bit of the 64 is never set and an ID is never negative where a
 * syscall result is read as signed. Generations run 1..CAP_GEN_MAX and skip 0 on wrap,
 * so no ID equals EXO_INVALID_CAP. Slots are handed out in rotation, which spreads
 * reuse over the free slots. An ID value repeats only after its slot has been reused
 * CAP_GEN_MAX times: at the 43,000 mints a second measured at full load, on a single
 * slot, that is about a hundred years. */
#define CAP_SLOT_BITS 16
#define CAP_GEN_BITS  47
#define CAP_SLOT_MASK ((UINT64_C(1) << CAP_SLOT_BITS) - 1)
#define CAP_GEN_MAX   ((UINT64_C(1) << CAP_GEN_BITS) - 1)
/* Test builds start every slot at a high generation, so that every ID in the running
 * system needs more than 32 bits and a path that truncates one fails at once. */
#ifndef EXO_CAP_FIRST_GENERATION
#define EXO_CAP_FIRST_GENERATION UINT64_C(1)
#endif

_Static_assert(EXO_MAX_CAPS <= (1u << CAP_SLOT_BITS), "capability slot index exceeds its ID bits");
_Static_assert(CAP_SLOT_BITS + CAP_GEN_BITS == 63, "a capability ID leaves exactly the sign bit clear");
_Static_assert(EXO_CAP_FIRST_GENERATION >= 1 && EXO_CAP_FIRST_GENERATION <= CAP_GEN_MAX,
               "first capability generation out of range");

static uint64_t slot_gen[EXO_MAX_CAPS];
static uint32_t alloc_cursor;
static uint64_t time_slice_changes;

/* Each task's room (cap.h), and what no task has been given yet. */
static struct account {
    exo_task_t task;
    uint32_t   room;
} accounts[EXO_CAP_ACCOUNTS];
static uint32_t unassigned_room;

static struct account *account_of(exo_task_t task) {
    for (int i = 0; task && i < EXO_CAP_ACCOUNTS; i++)
        if (accounts[i].task == task) return &accounts[i];
    return 0;
}

/* The task whose count a capability is on; 0 for one that is on nobody's. */
static exo_task_t payer(const struct exo_cap *cap) {
    if (cap->type == CAP_REPLY) return (exo_task_t)cap->resource;
    if (cap->type == CAP_DMA_PIN) return (exo_task_t)cap->bound_vaddr;
    return cap->type == CAP_SYNC_REPLY ? 0 : cap->owner;
}

/* One more capability on `task`'s count: false if it has no room, or no count at all. */
static bool charge(exo_task_t task) {
    if (!task) return true;
    struct account *account = account_of(task);
    if (!account || !account->room) return false;
    account->room--;
    return true;
}

/* One fewer. A task whose count is closed has had its capabilities revoked and its pins
 * passed on, so there is always a count to give the room back to. */
static void credit(exo_task_t task) {
    struct account *account = account_of(task);
    if (account) account->room++;
}

static inline cap_id_t make_cap_id(uint32_t slot, uint64_t gen) {
    return (gen << CAP_SLOT_BITS) | slot;
}

static inline int cap_id_to_slot(cap_id_t id) {
    if (id == EXO_INVALID_CAP) return -1;
    uint64_t slot = id & CAP_SLOT_MASK;
    return slot < EXO_MAX_CAPS ? (int)slot : -1;
}

static void scrub_frame(uint64_t phys_addr) {
    volatile uint64_t *p = arch_phys_ptr(phys_addr);
    for (size_t i = 0; i < (PAGE_SIZE / sizeof(uint64_t)); i++) {
        p[i] = 0;
    }
}

void exo_cap_init(void) {
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        cap_table[i] = (struct exo_cap){0};
        slot_gen[i]  = EXO_CAP_FIRST_GENERATION;
    }
    alloc_cursor = 0;
    time_slice_changes = 0;
    for (int i = 0; i < EXO_CAP_ACCOUNTS; i++) accounts[i] = (struct account){0};
    unassigned_room = EXO_MAX_CAPS - EXO_KERNEL_CAPS;
}

bool exo_cap_account_open(exo_task_t task) {
    if (!task || account_of(task)) return false;
    for (int i = 0; i < EXO_CAP_ACCOUNTS; i++) {
        if (!accounts[i].task) {
            accounts[i] = (struct account){.task = task};
            return true;
        }
    }
    return false;
}

bool exo_cap_room_give(exo_task_t from, exo_task_t to, uint32_t count) {
    struct account *giver = account_of(from), *taker = account_of(to);
    uint32_t *source = from ? (giver ? &giver->room : 0) : &unassigned_room;
    if (!source || !taker || giver == taker || *source < count) return false;
    *source -= count;
    taker->room += count;
    return true;
}

uint32_t exo_cap_room(exo_task_t task) {
    const struct account *account = account_of(task);
    return task ? (account ? account->room : 0) : unassigned_room;
}

void exo_cap_account_close(exo_task_t task, exo_task_t heir) {
    struct account *account = account_of(task), *next = account_of(heir);
    if (!account) return;
    if (next) next->room += account->room;
    *account = (struct account){0};
    /* What its requests still pin is its heir's from here on, and the room comes back
     * to the heir when the device lets go. */
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        if (cap_table[i].type == CAP_DMA_PIN && cap_table[i].bound_vaddr == task)
            cap_table[i].bound_vaddr = next ? heir : 0;
    }
}

uint64_t exo_cap_time_slice_changes(void) {
    return time_slice_changes;
}

cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    if (type == CAP_NONE || (rights & ~CAP_RIGHT_ALL) != 0) {
        return EXO_INVALID_CAP;
    }

    /* A frame of the kernel's choosing is taken once the count allows the capability:
     * what is counted is the resource as the capability will have it. A reply
     * capability of a task's own making names that task, so its count is known now. */
    const struct exo_cap wanted = {.owner = owner, .type = (uint16_t)type, .resource = resource};
    exo_task_t counted = payer(&wanted);
    if (!charge(counted)) return EXO_INVALID_CAP;

    bool newly_allocated = false;
    if (type == CAP_FRAME && resource == 0) {
        resource = pmm_alloc_frame();
        if (resource == 0) {
            credit(counted);
            return EXO_INVALID_CAP;
        }
        scrub_frame(resource);
        newly_allocated = true;
    }

    for (uint32_t n = 0; n < EXO_MAX_CAPS; n++) {
        uint32_t i = (alloc_cursor + n) % EXO_MAX_CAPS;
        if (cap_table[i].type == CAP_NONE) {
            alloc_cursor = (i + 1) % EXO_MAX_CAPS;
            cap_id_t id = make_cap_id(i, slot_gen[i]);
            cap_table[i] = (struct exo_cap){
                .id          = id,
                .owner       = owner,
                .type        = (uint16_t)type,
                .rights      = rights,
                .resource    = resource,
                .bound_space  = 0,
                .bound_vaddr = 0,
            };
            return id;
        }
    }

    if (newly_allocated) {
        pmm_free_frame(resource);
    }
    credit(counted);
    return EXO_INVALID_CAP;
}

const struct exo_cap *exo_cap_lookup(exo_task_t caller, cap_id_t id, uint16_t req_rights) {
    int slot = cap_id_to_slot(id);
    if (slot < 0) return 0;

    const struct exo_cap *cap = &cap_table[slot];
    if (cap->type == CAP_NONE || cap->id != id) return 0;
    if (cap->owner != caller) return 0;
    if ((cap->rights & req_rights) != req_rights) return 0;

    return cap;
}

exo_task_t exo_cap_holder(cap_id_t id, enum cap_type type) {
    int slot = cap_id_to_slot(id);
    if (slot < 0 || cap_table[slot].id != id || cap_table[slot].type != type) return 0;
    return cap_table[slot].owner;
}

/* Map what `cap` names, a frame or a device's registers, at `vaddr` of `space`, and note
 * in the capability where it is. */
static bool map_cap(struct exo_cap *cap, uint64_t space, uint64_t vaddr, uint16_t map_rights) {
    uint64_t pte_flags = MMU_MAP_USER;
    if (map_rights & CAP_RIGHT_WRITE) pte_flags |= MMU_MAP_WRITE;
    if (map_rights & CAP_RIGHT_EXEC) pte_flags |= MMU_MAP_EXEC;
    if (cap->type == CAP_MMIO) pte_flags |= MMU_MAP_NOCACHE;

    /* A device's registers need not start a page: the capability names where they are,
     * and what is bound is the page they are in. A frame's capability names its page. */
    if (!mmu_map_page(space, vaddr, cap->resource & ~(uint64_t)(PAGE_SIZE - 1), pte_flags)) return false;
    cap->bound_space = space;
    cap->bound_vaddr = vaddr;
    return true;
}

bool exo_cap_bind_page(exo_task_t caller, cap_id_t id, uint64_t target_space,
                       uint64_t vaddr, uint16_t map_rights) {
    int slot = cap_id_to_slot(id);
    if (slot < 0) return false;

    struct exo_cap *cap = &cap_table[slot];
    if (cap->type == CAP_NONE || cap->id != id) return false;
    if (cap->owner != caller) return false;
    if (cap->type != CAP_FRAME && cap->type != CAP_MMIO) return false;
    if ((cap->rights & map_rights) != map_rights) return false;
    if (cap->bound_space != 0) return false;
    return map_cap(cap, target_space, vaddr, map_rights);
}

bool exo_cap_place(exo_task_t caller, cap_id_t id, exo_task_t child, uint64_t child_space,
                   uint64_t vaddr, uint16_t map_rights) {
    const struct exo_cap *held = exo_cap_lookup(caller, id, map_rights | CAP_RIGHT_GRANT);
    if (!held || held->type != CAP_FRAME || held->bound_space != 0 || !charge(child)) return false;

    struct exo_cap *cap = &cap_table[cap_id_to_slot(id)];
    if (!map_cap(cap, child_space, vaddr, map_rights)) {
        credit(child);
        return false;
    }
    credit(caller);
    cap->owner = child;
    cap->rights = map_rights;
    return true;
}

bool exo_cap_unbind_page(exo_task_t caller, cap_id_t id) {
    int slot = cap_id_to_slot(id);
    if (slot < 0) return false;

    struct exo_cap *cap = &cap_table[slot];
    if (cap->type == CAP_NONE || cap->id != id) return false;
    if (cap->owner != caller) return false;
    if (cap->bound_space == 0) return false;

    mmu_unmap_page(cap->bound_space, cap->bound_vaddr);
    cap->bound_space  = 0;
    cap->bound_vaddr = 0;
    return true;
}

bool exo_cap_grant(exo_task_t caller, cap_id_t id, exo_task_t new_owner, uint16_t new_rights) {
    int slot = cap_id_to_slot(id);
    if (slot < 0) return false;

    struct exo_cap *cap = &cap_table[slot];
    if (cap->type == CAP_NONE || cap->id != id) return false;
    if (cap->owner != caller) return false;
    if (!(cap->rights & CAP_RIGHT_GRANT)) return false;
    if (cap->bound_space != 0) return false;

    /* It moves to the new owner's count, unless it is on someone else's wherever it is
     * held (a reply capability): the new owner needs room for it. */
    struct exo_cap moved = *cap;
    moved.owner = new_owner;
    exo_task_t from = payer(cap), to = payer(&moved);
    if (from != to) {
        if (!charge(to)) return false;
        credit(from);
    }

    cap->rights &= new_rights;
    cap->owner   = new_owner;
    if (cap->type == CAP_TIME_SLICE) time_slice_changes++;
    return true;
}

cap_id_t exo_cap_dup(exo_task_t caller, cap_id_t id, exo_task_t new_owner, uint16_t new_rights) {
    const struct exo_cap *src = exo_cap_lookup(caller, id, CAP_RIGHT_GRANT);
    if (!src || (src->type != CAP_FRAME && src->type != CAP_DISK &&
                 src->type != CAP_MMIO && src->type != CAP_ENDPOINT &&
                 src->type != CAP_NOTIFICATION && src->type != CAP_DOORBELL)) {
        return EXO_INVALID_CAP;
    }

    return exo_cap_mint(new_owner, src->type, src->resource, src->rights & new_rights);
}

cap_id_t exo_cap_pin_dma_frame(exo_task_t owner, uint64_t space, uint64_t vaddr,
                               size_t length, bool device_writes, uint64_t *phys_addr) {
    uint64_t offset = vaddr & (PAGE_SIZE - 1);
    if (!owner || !space || !phys_addr || !length || length > PAGE_SIZE - offset ||
        !mmu_check_user_page(space, vaddr, device_writes)) return EXO_INVALID_CAP;

    uint16_t rights = device_writes ? CAP_RIGHT_WRITE : CAP_RIGHT_READ;
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        const struct exo_cap *cap = &cap_table[i];
        if (cap->owner != owner || cap->type != CAP_FRAME ||
            (cap->rights & rights) != rights || cap->bound_space != space ||
            cap->bound_vaddr != vaddr - offset ||
            mmu_virt_to_phys(space, vaddr) != cap->resource + offset) continue;
        uint64_t phys = cap->resource + offset;
        /* The pin is the kernel's, on the count of the task whose request it serves. */
        if (!charge(owner)) return EXO_INVALID_CAP;
        cap_id_t pin = exo_cap_mint(0, CAP_DMA_PIN, cap->resource, CAP_RIGHT_READ);
        if (pin == EXO_INVALID_CAP) {
            credit(owner);
            return EXO_INVALID_CAP;
        }
        cap_table[cap_id_to_slot(pin)].bound_vaddr = owner;
        *phys_addr = phys;
        return pin;
    }
    return EXO_INVALID_CAP;
}

bool exo_cap_unpin_dma_frame(cap_id_t pin) {
    const struct exo_cap *cap = exo_cap_lookup(0, pin, 0);
    return cap && cap->type == CAP_DMA_PIN && exo_cap_revoke(0, pin);
}

bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count) {
    if (!segments || !count) return false;
    while (*count) {
        struct exo_dma_segment *segment = &segments[*count - 1];
        if (!exo_cap_unpin_dma_frame(segment->pin)) return false;
        *segment = (struct exo_dma_segment){0};
        (*count)--;
    }
    return true;
}

enum exo_dma_pin_result exo_cap_pin_dma_range(exo_task_t owner, uint64_t space,
                                             uint64_t vaddr, size_t length,
                                             bool device_writes,
                                             struct exo_dma_segment *segments,
                                             size_t capacity, size_t *count) {
    if (!count) return EXO_DMA_PIN_INVALID;
    *count = 0;
    if (!segments || !length || length - 1 > UINT64_MAX - vaddr)
        return EXO_DMA_PIN_INVALID;

    size_t required = (size_t)((vaddr & (PAGE_SIZE - 1)) + (length - 1)) / PAGE_SIZE + 1;
    if (required > capacity) return EXO_DMA_PIN_INVALID;

    size_t remaining = length;
    while (remaining) {
        size_t chunk = PAGE_SIZE - (size_t)(vaddr & (PAGE_SIZE - 1));
        if (chunk > remaining) chunk = remaining;
        uint64_t phys;
        cap_id_t pin = exo_cap_pin_dma_frame(owner, space, vaddr, chunk,
                                             device_writes, &phys);
        if (pin == EXO_INVALID_CAP) {
            return exo_cap_unpin_dma_range(segments, count)
                       ? EXO_DMA_PIN_INVALID : EXO_DMA_PIN_CLEANUP_FAILED;
        }
        segments[(*count)++] = (struct exo_dma_segment){pin, phys, chunk};
        vaddr += chunk;
        remaining -= chunk;
    }
    return EXO_DMA_PIN_OK;
}

bool exo_cap_resource_in_use(enum cap_type type, uint64_t resource) {
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        if (cap_table[i].type == type && cap_table[i].resource == resource)
            return true;
    }
    return false;
}

bool exo_cap_next_writable(enum cap_type type, exo_task_t owner, size_t *cursor,
                           uint64_t *resource) {
    while (*cursor < EXO_MAX_CAPS) {
        const struct exo_cap *cap = &cap_table[(*cursor)++];
        if (cap->type == type && cap->owner == owner && (cap->rights & CAP_RIGHT_WRITE)) {
            *resource = cap->resource;
            return true;
        }
    }
    return false;
}

bool exo_cap_revoke(exo_task_t caller, cap_id_t id) {
    int slot = cap_id_to_slot(id);
    if (slot < 0) return false;

    struct exo_cap *cap = &cap_table[slot];
    if (cap->type == CAP_NONE || cap->id != id) return false;
    bool is_reply_target = (cap->type == CAP_REPLY && cap->resource == (uint64_t)caller);
    if (cap->owner != caller && caller != 0 && !is_reply_target) return false;

    uint64_t phys = cap->resource;
    uint16_t type = cap->type;
    credit(payer(cap));

    if (cap->bound_space != 0) {
        mmu_unmap_page(cap->bound_space, cap->bound_vaddr);
        cap->bound_space  = 0;
        cap->bound_vaddr = 0;
    }

    slot_gen[slot] = slot_gen[slot] == CAP_GEN_MAX ? 1 : slot_gen[slot] + 1;
    cap_table[slot] = (struct exo_cap){0};
    if (type == CAP_TIME_SLICE) time_slice_changes++;

    if ((type == CAP_FRAME || type == CAP_DMA_PIN) && phys != 0) {
        bool still_referenced = false;
        for (int i = 0; i < EXO_MAX_CAPS; i++) {
            if ((cap_table[i].type == CAP_FRAME || cap_table[i].type == CAP_DMA_PIN) &&
                cap_table[i].resource == phys) {
                still_referenced = true;
                break;
            }
        }
        if (!still_referenced) {
            pmm_free_frame(phys);
        }
    }

    return true;
}

size_t exo_cap_revoke_by_owner(exo_task_t owner) {
    if (owner == 0) return 0;
    size_t revoked = 0;
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        if (cap_table[i].type != CAP_NONE &&
            (cap_table[i].owner == owner ||
             ((cap_table[i].type == CAP_REPLY || cap_table[i].type == CAP_SYNC_REPLY) &&
              cap_table[i].resource == (uint64_t)owner))) {
            if (exo_cap_revoke(0, cap_table[i].id)) {
                revoked++;
            }
        }
    }
    return revoked;
}


bool exo_cap_next_info(exo_task_t caller, bool privileged, size_t *slot, struct exo_cap_info *out) {
    while (*slot < EXO_MAX_CAPS) {
        const struct exo_cap *cap = &cap_table[(*slot)++];
        if (cap->type == CAP_NONE || (!privileged && cap->owner != caller)) continue;
        out->id          = cap->id;
        out->owner       = cap->owner;
        out->type        = cap->type;
        out->rights      = cap->rights;
        out->resource    = cap->resource;
        out->bound_vaddr = cap->bound_vaddr;
        return true;
    }
    return false;
}

