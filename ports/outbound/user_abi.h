#ifndef _PORTS_OUTBOUND_USER_ABI_H_
#define _PORTS_OUTBOUND_USER_ABI_H_

/* What a user program is on this architecture, beyond the address map every architecture
 * shares (exo_config.h). The architecture defines, in
 * user_abi_arch.h (under adapters/arch), found on the include path:
 *
 *   ARCH_USER_VADDR_MAX  One past the highest user address. Every user address is in
 *                        [USER_CODE_BASE, ARCH_USER_VADDR_MAX).
 *   ARCH_ELF_MACHINE     The e_machine value of a program the ELF loader accepts.
 *   ARCH_ELF_CLASS       Its e_ident[EI_CLASS]: 1 for a CPU of 32 bits, 2 for one of 64. */
#include "user_abi_arch.h"
#include "exo_config.h"

_Static_assert(USER_VGA_MMIO_VADDR < ARCH_USER_VADDR_MAX,
               "the shared address map must fit below the architecture's user limit");

#endif /* !_PORTS_OUTBOUND_USER_ABI_H_ */
