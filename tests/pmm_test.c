/* Host test of the frame allocator against a made-up memory map. Built twice by
 * `make test-pmm`: with the architecture's RAM window, and with one that starts at 2 GiB
 * (tests/pmm_high), where no frame number equals its address shifted down. */
#include <assert.h>
#include <stdio.h>
#include "../core/mm/pmm.c"

#define PAGE(n) (ARCH_RAM_BASE + (uint64_t)(n) * PAGE_SIZE)

/* Frames of the window this map leaves free: 0-2, 4-7, 17-19, 32, 34-35 and the last two. */
static const struct memory_region map[] = {
    {ARCH_RAM_BASE - 2 * PAGE_SIZE, 10 * PAGE_SIZE, true}, /* starts below the window */
    {PAGE(3) + 1, 1, false},                               /* one byte claims its frame */
    {PAGE(16) + 100, 4 * PAGE_SIZE, true},                 /* only whole frames are freed */
    {PAGE(32), 4 * PAGE_SIZE, true},
    {PAGE(33), PAGE_SIZE, false},                          /* a later region decides */
    {ARCH_RAM_LIMIT - 2 * PAGE_SIZE, 8 * PAGE_SIZE, true}, /* runs past the window */
    {0, ARCH_RAM_BASE, true},                              /* wholly outside: ignored */
    {UINT64_MAX - PAGE_SIZE, 4 * PAGE_SIZE, false},        /* wraps: ignored, no overflow */
};
enum { MAP_REGIONS = sizeof(map) / sizeof(map[0]), FREE_FRAMES = 15 };
static const uint64_t last = (ARCH_RAM_LIMIT - ARCH_RAM_BASE) / PAGE_SIZE - 1;

bool arch_memory_next(const struct boot_info *info, size_t *cursor, struct memory_region *out) {
    assert(info == (const struct boot_info *)map); /* handed through untouched */
    if (*cursor >= MAP_REGIONS) return false;
    *out = map[(*cursor)++];
    return true;
}

static void init(void) {
    pmm_init((const struct boot_info *)map);
    assert(pmm_free_frames() == FREE_FRAMES);
}

int main(void) {
    const uint64_t expected[FREE_FRAMES] = {
        PAGE(0), PAGE(1), PAGE(2), PAGE(4), PAGE(5), PAGE(6), PAGE(7), PAGE(17), PAGE(18),
        PAGE(19), PAGE(32), PAGE(34), PAGE(35), PAGE(last - 1), PAGE(last),
    };

    /* Every free frame is handed out once, lowest first, and then there are none. */
    init();
    for (int i = 0; i < FREE_FRAMES; i++) assert(pmm_alloc_frame() == expected[i]);
    assert(pmm_alloc_frame() == 0 && pmm_free_frames() == 0);

    /* A freed frame is the next one allocated; a second free of it changes nothing. */
    pmm_free_frame(PAGE(18));
    pmm_free_frame(PAGE(18));
    assert(pmm_free_frames() == 1 && pmm_alloc_frame() == PAGE(18));

    /* Addresses that are not this allocator's frames cannot be freed. */
    pmm_free_frame(0);
    pmm_free_frame(ARCH_RAM_BASE - PAGE_SIZE);
    pmm_free_frame(ARCH_RAM_LIMIT);
    pmm_free_frame(PAGE(4) + 1);
    assert(pmm_free_frames() == 0);

    /* A run of frames: the first place it fits, and nowhere if it fits nowhere. */
    init();
    assert(pmm_alloc_contiguous(0) == 0);
    assert(pmm_alloc_contiguous(5) == 0 && pmm_free_frames() == FREE_FRAMES);
    assert(pmm_alloc_contiguous(4) == PAGE(4) && pmm_free_frames() == FREE_FRAMES - 4);
    assert(pmm_alloc_contiguous(3) == PAGE(0));
    assert(pmm_alloc_contiguous(3) == PAGE(17));
    assert(pmm_alloc_contiguous(2) == PAGE(34));
    assert(pmm_alloc_contiguous(2) == PAGE(last - 1));
    assert(pmm_alloc_contiguous(2) == 0);
    assert(pmm_alloc_contiguous(1) == PAGE(32) && pmm_free_frames() == 0);

    printf("frame allocator tests passed (RAM window %#llx..%#llx)\n",
           (unsigned long long)ARCH_RAM_BASE, (unsigned long long)ARCH_RAM_LIMIT);
    return 0;
}
