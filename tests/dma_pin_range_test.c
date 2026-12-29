#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "cap/cap.h"
#include "mm/pmm.h"
#include "mmu.h"

#define FRAME_COUNT 3

static _Alignas(4096) uint8_t frames[FRAME_COUNT][PAGE_SIZE];
static bool allocated[FRAME_COUNT];
static unsigned freed;

struct mapping {
    uint64_t space, vaddr, phys, flags;
};
static struct mapping mappings[FRAME_COUNT];

uint64_t pmm_alloc_frame(void) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (!allocated[i]) {
            allocated[i] = true;
            return (uint64_t)(uintptr_t)frames[i];
        }
    }
    return 0;
}

void pmm_free_frame(uint64_t phys) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (phys == (uint64_t)(uintptr_t)frames[i]) {
            assert(allocated[i]);
            allocated[i] = false;
            freed++;
            return;
        }
    }
    assert(false);
}

bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (!mappings[i].space) {
            mappings[i] = (struct mapping){space, vaddr, phys, flags};
            return true;
        }
    }
    return false;
}

void mmu_unmap_page(uint64_t space, uint64_t vaddr) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (mappings[i].space == space && mappings[i].vaddr == vaddr) {
            mappings[i] = (struct mapping){0};
            return;
        }
    }
    assert(false);
}

uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (mappings[i].space == space &&
            mappings[i].vaddr == (vaddr & ~(PAGE_SIZE - 1)))
            return mappings[i].phys + (vaddr & (PAGE_SIZE - 1));
    }
    return 0;
}

bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        if (mappings[i].space == space &&
            mappings[i].vaddr == (vaddr & ~(PAGE_SIZE - 1)))
            return (mappings[i].flags & MMU_MAP_USER) &&
                   (!write || (mappings[i].flags & MMU_MAP_WRITE));
    }
    return false;
}

int main(void) {
    const uint64_t space = 0x1000, base = 0x71000000;
    cap_id_t caps[FRAME_COUNT];
    struct exo_dma_segment segments[FRAME_COUNT];
    size_t count = 0;
    exo_cap_init();
    /* Room for the frames and for one pin more: three are needed below. */
    assert(exo_cap_account_open(7) && exo_cap_room_give(0, 7, FRAME_COUNT + 1));
    for (unsigned i = 0; i < FRAME_COUNT; i++) {
        caps[i] = exo_cap_mint(7, CAP_FRAME, 0, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        assert(caps[i]);
        assert(exo_cap_bind_page(7, caps[i], space, base + i * PAGE_SIZE,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE));
    }

    assert(exo_cap_pin_dma_range(7, space, base + 511, 2 * PAGE_SIZE + 2, true,
                                 segments, 2, &count) == EXO_DMA_PIN_INVALID && !count);
    assert(exo_cap_pin_dma_range(7, space, UINT64_MAX - 2, 4, true,
                                 segments, 3, &count) == EXO_DMA_PIN_INVALID && !count);
    assert(exo_cap_pin_dma_range(7, space, base, 0, true,
                                 segments, 3, &count) == EXO_DMA_PIN_INVALID && !count);

    mappings[2].flags &= ~MMU_MAP_WRITE;
    assert(exo_cap_pin_dma_range(7, space, base + 511, 2 * PAGE_SIZE + 2, true,
                                 segments, 3, &count) == EXO_DMA_PIN_INVALID && !count);
    mappings[2].flags |= MMU_MAP_WRITE;

    /* The second pin finds no room: the first is given back, and the room with it. */
    assert(exo_cap_pin_dma_range(7, space, base + 511, 2 * PAGE_SIZE + 2, false,
                                 segments, 3, &count) == EXO_DMA_PIN_INVALID && !count);
    assert(exo_cap_room(7) == 1 && exo_cap_room_give(0, 7, 8));

    assert(exo_cap_pin_dma_range(7, space, base + 511, 2 * PAGE_SIZE + 2, true,
                                 segments, 3, &count) == EXO_DMA_PIN_OK && count == 3);
    assert(segments[0].phys_addr == (uint64_t)(uintptr_t)frames[0] + 511 &&
           segments[0].length == PAGE_SIZE - 511);
    assert(segments[1].phys_addr == (uint64_t)(uintptr_t)frames[1] &&
           segments[1].length == PAGE_SIZE);
    assert(segments[2].phys_addr == (uint64_t)(uintptr_t)frames[2] &&
           segments[2].length == 513);
    assert(exo_cap_revoke_by_owner(7) == FRAME_COUNT && freed == 0);

    cap_id_t saved = segments[2].pin;
    segments[2].pin = EXO_INVALID_CAP;
    assert(!exo_cap_unpin_dma_range(segments, &count) && count == 3 && freed == 0);
    segments[2].pin = saved;
    assert(exo_cap_unpin_dma_range(segments, &count) && count == 0);
    assert(freed == FRAME_COUNT);
    puts("DMA range pin tests passed");
    return 0;
}
