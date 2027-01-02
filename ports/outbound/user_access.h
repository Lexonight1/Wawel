#ifndef _PORTS_OUTBOUND_USER_ACCESS_H_
#define _PORTS_OUTBOUND_USER_ACCESS_H_

/* The window in which the kernel may touch a user page. Every kernel read or write
 * through a user address, after the address has been validated, sits between these two
 * calls. Outside them the CPU refuses such an access where it can (x86 SMAP; the
 * counterparts are RISC-V sstatus.SUM and ARM PAN). Both calls do nothing on a CPU
 * without the protection. Keep the window short and leave it on every path: no return,
 * break or goto between the two calls. */
static inline void arch_user_access_begin(void);
static inline void arch_user_access_end(void);

/* The architecture defines both, inline: they bracket every copy to or from a user
 * program. The header is user_access_arch.h (under adapters/arch), found on the include
 * path. Host tests shadow this file with empty functions (tests/sync_stubs). */
#include "user_access_arch.h"

#endif /* !_PORTS_OUTBOUND_USER_ACCESS_H_ */
