#include "pmm.h"

/* One bit per frame of the architecture's RAM window; a set bit is a frame in use. */
#define PMM_FRAMES ((ARCH_RAM_LIMIT - ARCH_RAM_BASE) / PAGE_SIZE)

static uint64_t frame_bitmap[(PMM_FRAMES + 63) / 64];
static uint64_t used_frames = PMM_FRAMES;
static uint64_t search_hint; /* Speeds up sequential allocations */

static inline uint64_t frame_address(uint64_t frame) {
    return ARCH_RAM_BASE + (frame << PAGE_SHIFT);
}

static inline void bitmap_set(uint64_t frame) {
    frame_bitmap[frame / 64] |= (1ULL << (frame % 64));
}

static inline void bitmap_clear(uint64_t frame) {
    frame_bitmap[frame / 64] &= ~(1ULL << (frame % 64));
}

static inline int bitmap_test(uint64_t frame) {
    return (frame_bitmap[frame / 64] >> (frame % 64)) & 1ULL;
}

/* Apply one region of the memory map. A usable region frees the whole frames inside it;
 * any other claims every frame it touches. The part outside the window is ignored. */
static void apply_region(const struct memory_region *region) {
    uint64_t start = region->base, end = region->base + region->len;
    if (end < start) end = UINT64_MAX; /* the region runs past the end of the address space */
    if (start < ARCH_RAM_BASE) start = ARCH_RAM_BASE;
    if (end > ARCH_RAM_LIMIT) end = ARCH_RAM_LIMIT;
    if (region->usable) {
        start = (start + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        end &= ~(PAGE_SIZE - 1);
    } else {
        start &= ~(PAGE_SIZE - 1);
        end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    }

    for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
        uint64_t frame = (addr - ARCH_RAM_BASE) >> PAGE_SHIFT;
        if (region->usable && bitmap_test(frame)) {
            bitmap_clear(frame);
            used_frames--;
        } else if (!region->usable && !bitmap_test(frame)) {
            bitmap_set(frame);
            used_frames++;
        }
    }
}

void pmm_init(const struct boot_info *info) {
    /* Everything is in use until the memory map says otherwise. */
    for (size_t i = 0; i < sizeof(frame_bitmap) / sizeof(frame_bitmap[0]); i++) {
        frame_bitmap[i] = ~0ULL;
    }
    used_frames = PMM_FRAMES;
    search_hint = 0;

    struct memory_region region;
    for (size_t cursor = 0; arch_memory_next(info, &cursor, &region);) {
        apply_region(&region);
    }
}

uint64_t pmm_alloc_frame(void) {
    for (uint64_t pass = 0; pass < 2; pass++) {
        uint64_t start = (pass == 0) ? search_hint : 0;
        uint64_t end   = (pass == 0) ? PMM_FRAMES : search_hint;

        for (uint64_t idx = start / 64; idx < (end + 63) / 64; idx++) {
            if (frame_bitmap[idx] == ~0ULL) {
                continue; /* All 64 frames in this word are busy */
            }
            for (uint64_t bit = 0; bit < 64; bit++) {
                uint64_t frame = idx * 64 + bit;
                if (frame < start || frame >= end) continue;
                if (!bitmap_test(frame)) {
                    bitmap_set(frame);
                    used_frames++;
                    search_hint = frame + 1;
                    return frame_address(frame);
                }
            }
        }
    }
    return 0; /* Out of physical memory */
}

void pmm_free_frame(uint64_t phys_addr) {
    if (phys_addr < ARCH_RAM_BASE || phys_addr >= ARCH_RAM_LIMIT ||
        (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return; /* Not a frame this allocator hands out */
    }
    uint64_t frame = (phys_addr - ARCH_RAM_BASE) >> PAGE_SHIFT;

    if (bitmap_test(frame)) {
        bitmap_clear(frame);
        used_frames--;
        if (frame < search_hint) {
            search_hint = frame;
        }
    }
}

uint64_t pmm_alloc_contiguous(size_t count) {
    if (count == 0) return 0;
    if (count == 1) return pmm_alloc_frame();

    uint64_t run = 0;
    uint64_t run_start = 0;

    for (uint64_t frame = 0; frame < PMM_FRAMES; frame++) {
        if (!bitmap_test(frame)) {
            if (run == 0) run_start = frame;
            run++;
            if (run == count) {
                for (uint64_t f = run_start; f < run_start + count; f++) {
                    bitmap_set(f);
                }
                used_frames += count;
                return frame_address(run_start);
            }
        } else {
            run = 0;
        }
    }
    return 0;
}

uint64_t pmm_free_frames(void) { return PMM_FRAMES - used_frames; }
