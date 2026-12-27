#include "syscall_internal.h"
#include "mmu.h"

int64_t exo_user_string_length(uint64_t space, uint64_t vaddr, size_t max_len) {
    if (vaddr < USER_CODE_BASE || vaddr >= ARCH_USER_VADDR_MAX || max_len == 0) {
        return -1;
    }
    uint64_t avail = ARCH_USER_VADDR_MAX - vaddr;
    size_t limit = (max_len < avail) ? max_len : (size_t)avail;
    uint64_t last_checked_page = ~0ULL;

    for (size_t i = 0; i < limit; i++) {
        uint64_t cur  = vaddr + i;
        uint64_t page = cur & ~0xFFFULL;
        if (page != last_checked_page) {
            if (!mmu_check_user_page(space, page, false)) return -1;
            last_checked_page = page;
        }
        char ch;
        exo_copy_from_user(&ch, cur, 1);
        if (ch == '\0') {
            return (int64_t)i;
        }
    }
    return -1;
}

bool exo_validate_user_buffer(uint64_t space, uint64_t vaddr, size_t max_len, bool require_write) {
    if (vaddr < USER_CODE_BASE || vaddr >= ARCH_USER_VADDR_MAX || max_len == 0) {
        return false;
    }
    if ((uint64_t)max_len > ARCH_USER_VADDR_MAX - vaddr) {
        return false;
    }

    uint64_t start_page = vaddr & ~0xFFFULL;
    uint64_t end_page   = (vaddr + (uint64_t)max_len - 1ULL) & ~0xFFFULL;

    for (uint64_t page = start_page; page <= end_page; page += 0x1000ULL) {
        if (!mmu_check_user_page(space, page, require_write)) {
            return false;
        }
    }
    return true;
}
