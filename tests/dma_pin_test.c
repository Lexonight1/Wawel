#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "cap/cap.h"
#include "mm/pmm.h"
#include "mmu.h"

static _Alignas(4096) uint8_t frame[PAGE_SIZE];
static bool allocated;
static unsigned freed;
static uint64_t mapped_space, mapped_vaddr, mapped_phys, mapped_flags;

uint64_t pmm_alloc_frame(void) {
    if (allocated) return 0;
    allocated = true;
    return (uint64_t)(uintptr_t)frame;
}

void pmm_free_frame(uint64_t phys) {
    assert(allocated && phys == (uint64_t)(uintptr_t)frame);
    allocated = false;
    freed++;
}

bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    if (mapped_space) return false;
    mapped_space = space;
    mapped_vaddr = vaddr;
    mapped_phys = phys;
    mapped_flags = flags;
    return true;
}

void mmu_unmap_page(uint64_t space, uint64_t vaddr) {
    assert(mapped_space == space && mapped_vaddr == vaddr);
    mapped_space = mapped_vaddr = mapped_phys = mapped_flags = 0;
}

uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) {
    if (mapped_space != space || (vaddr & ~(PAGE_SIZE - 1)) != mapped_vaddr) return 0;
    return mapped_phys + (vaddr & (PAGE_SIZE - 1));
}

bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    return mapped_space == space && (vaddr & ~(PAGE_SIZE - 1)) == mapped_vaddr &&
           (mapped_flags & MMU_MAP_USER) && (!write || (mapped_flags & MMU_MAP_WRITE));
}

int main(void) {
    const uint64_t space = 0x1000, address = 0x71000000;
    uint64_t phys = 0;
    exo_cap_init();
    assert(exo_cap_account_open(7) && exo_cap_room_give(0, 7, 8));

    cap_id_t frame_cap = exo_cap_mint(7, CAP_FRAME, 0, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    assert(frame_cap && exo_cap_bind_page(7, frame_cap, space, address, CAP_RIGHT_READ));
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, true, &phys));
    cap_id_t read_pin = exo_cap_pin_dma_frame(7, space, address + 2, 512, false, &phys);
    assert(read_pin && phys == (uint64_t)(uintptr_t)frame + 2);
    assert(!exo_cap_pin_dma_frame(8, space, address, 512, false, &phys));
    assert(!exo_cap_pin_dma_frame(7, space + PAGE_SIZE, address, 512, false, &phys));
    assert(!exo_cap_pin_dma_frame(7, space, address + PAGE_SIZE - 1, 2, false, &phys));
    assert(!exo_cap_pin_dma_frame(7, space, address, 0, false, &phys));
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, false, NULL));
    mapped_phys += PAGE_SIZE;
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, false, &phys));
    mapped_phys -= PAGE_SIZE;
    cap_id_t early_pin = exo_cap_pin_dma_frame(7, space, address + PAGE_SIZE - 1,
                                              1, false, &phys);
    assert(early_pin && exo_cap_unpin_dma_frame(early_pin));
    assert(allocated && freed == 0);
    assert(exo_cap_revoke(7, frame_cap));
    assert(allocated && freed == 0);
    assert(exo_cap_unpin_dma_frame(read_pin));
    assert(!exo_cap_unpin_dma_frame(read_pin));
    assert(!allocated && freed == 1);

    frame_cap = exo_cap_mint(7, CAP_FRAME, 0, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    assert(frame_cap && exo_cap_bind_page(7, frame_cap, space, address,
                                         CAP_RIGHT_READ | CAP_RIGHT_WRITE));
    cap_id_t pin1 = exo_cap_pin_dma_frame(7, space, address, PAGE_SIZE, true, &phys);
    cap_id_t pin2 = exo_cap_pin_dma_frame(7, space, address, 512, false, &phys);
    assert(pin1 && pin2 && pin1 != pin2);
    assert(exo_cap_revoke_by_owner(7) == 1);
    assert(allocated && freed == 1);
    assert(exo_cap_unpin_dma_frame(pin1));
    assert(allocated && freed == 1);
    assert(exo_cap_unpin_dma_frame(pin2));
    assert(!allocated && freed == 2);

    frame_cap = exo_cap_mint(7, CAP_FRAME, 0, CAP_RIGHT_WRITE);
    assert(frame_cap && exo_cap_bind_page(7, frame_cap, space, address, CAP_RIGHT_WRITE));
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, false, &phys));
    /* The table is full, which the kernel's own capabilities can make it: no pin, nothing
     * written, and the task's room is not spent on what it did not get. */
    static cap_id_t filler[EXO_MAX_CAPS];
    unsigned filled = 0;
    while ((filler[filled] = exo_cap_mint(0, CAP_DOORBELL, filled, CAP_RIGHT_WRITE))) filled++;
    uint32_t room = exo_cap_room(7);
    phys = 123;
    assert(filled == EXO_MAX_CAPS - 1);
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, true, &phys) && phys == 123);
    assert(exo_cap_room(7) == room);
    while (filled) assert(exo_cap_revoke(0, filler[--filled]));
    assert(exo_cap_revoke(7, frame_cap));
    assert(!allocated && freed == 3);

    cap_id_t mmio = exo_cap_mint(7, CAP_MMIO, 0xB8000, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    assert(mmio && exo_cap_bind_page(7, mmio, space, address, CAP_RIGHT_READ | CAP_RIGHT_WRITE));
    assert(!exo_cap_pin_dma_frame(7, space, address, 512, true, &phys));
    assert(!exo_cap_unpin_dma_frame(mmio));
    assert(exo_cap_revoke(7, mmio));

    /* A device whose registers do not start a page, as eight virtio transports to a page
     * are on one machine: the capability names their address, binding maps their page,
     * and whoever maps it adds the offset. */
    cap_id_t packed = exo_cap_mint(7, CAP_MMIO, 0x0A003C00, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    assert(packed && exo_cap_bind_page(7, packed, space, address, CAP_RIGHT_READ | CAP_RIGHT_WRITE));
    assert(mapped_phys == 0x0A003000 && (mapped_flags & MMU_MAP_NOCACHE));
    assert(mmu_virt_to_phys(space, address + 0xC00) == 0x0A003C00);
    assert(exo_cap_revoke(7, packed) && !mapped_space);
    puts("DMA frame pin tests passed");
    return 0;
}
