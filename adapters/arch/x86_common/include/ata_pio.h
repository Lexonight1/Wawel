#ifndef _ARCH_X86_COMMON_ATA_PIO_H_
#define _ARCH_X86_COMMON_ATA_PIO_H_

#include "block.h"

extern const struct block_ops ata_pio_block_ops;

/* Register the supported primary disk and report other present devices. */
void ata_pio_probe_candidates(void);

#endif
