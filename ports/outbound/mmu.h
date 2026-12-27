#ifndef _PORTS_OUTBOUND_MMU_H_
#define _PORTS_OUTBOUND_MMU_H_

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Portable page mapping flags (translated to hardware PTE bits by the arch adapter) */
#define MMU_MAP_READ    (1ULL << 0)
#define MMU_MAP_WRITE   (1ULL << 1)
#define MMU_MAP_EXEC    (1ULL << 2)
#define MMU_MAP_USER    (1ULL << 3)
#define MMU_MAP_NOCACHE (1ULL << 4)

uint64_t mmu_current_space(void);
void     mmu_switch_space(uint64_t root_phys);
void     mmu_flush_page(uint64_t virt_addr);

bool     mmu_map_page(uint64_t root_phys, uint64_t virt_addr, uint64_t phys_addr, uint64_t map_flags);
void     mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr);
uint64_t mmu_virt_to_phys(uint64_t root_phys, uint64_t virt_addr);
bool     mmu_check_user_page(uint64_t root_phys, uint64_t virt_addr, bool require_write);

uint64_t mmu_create_address_space(uint64_t kernel_root_phys);
void     mmu_destroy_address_space(uint64_t target_root_phys, uint64_t kernel_root_phys);

#endif /* !_PORTS_OUTBOUND_MMU_H_ */
