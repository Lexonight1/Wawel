#ifndef _ARCH_X86_COMMON_AHCI_H_
#define _ARCH_X86_COMMON_AHCI_H_

#include <stdbool.h>
#include "boot_info.h"

/* Single-threaded discovery; returns whether legacy IDE ports are safe to probe. */
bool ahci_discover_storage(const struct boot_info *info);

#endif
