#ifndef _EXO_SYSCALL_INTERNAL_H_
#define _EXO_SYSCALL_INTERNAL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "syscall.h"
#include "exo_config.h"
#include "user_abi.h"
#include "user_access.h"

/* User-pointer & page-permission validators (exo/syscall_mem.c) */
bool exo_validate_user_buffer(uint64_t space, uint64_t vaddr, size_t max_len, bool require_write);
/* Length, NUL excluded, of the string at vaddr if it and its NUL lie in readable user
 * pages within max_len bytes; -1 otherwise. The string is the task's to change at any
 * time: read it again only through exo_copy_from_user(), and for no more than this
 * length. */
int64_t exo_user_string_length(uint64_t space, uint64_t vaddr, size_t max_len);

/* Copy between kernel memory and a user buffer the caller has validated. The user-access
 * window is open for the copy and for nothing else, so no other code runs inside it. */
static inline void exo_copy_from_user(void *kernel_dst, uint64_t user_src, size_t len) {
    const uint8_t *src = (const uint8_t *)(uintptr_t)user_src;
    uint8_t *dst = kernel_dst;
    arch_user_access_begin();
    for (size_t i = 0; i < len; i++) dst[i] = src[i];
    arch_user_access_end();
}

static inline void exo_copy_to_user(uint64_t user_dst, const void *kernel_src, size_t len) {
    const uint8_t *src = kernel_src;
    uint8_t *dst = (uint8_t *)(uintptr_t)user_dst;
    arch_user_access_begin();
    for (size_t i = 0; i < len; i++) dst[i] = src[i];
    arch_user_access_end();
}

/* Each dispatcher claims the syscall `number` or returns false so the next is tried.
 * exo_syscall_enter() reads the number from the frame once and hands it to them. */

/* Capability & IPC hypercalls (exo/syscall_ipc.c) */
bool exo_dispatch_cap_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                              struct trapframe *tf);
bool exo_dispatch_notification_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                                       struct trapframe *tf);
void exo_notification_mailbox_ready(exo_task_t target, cap_id_t item);
bool exo_mailbox_contains(exo_task_t target, cap_id_t expected);
void exo_mailbox_space_available(int slot);

/* Hardware I/O, ELF spawn & inspection hypercalls (exo/syscall_io.c) */
bool exo_dispatch_io_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                             struct trapframe *tf);
bool exo_dispatch_block_async_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                                       struct trapframe *tf);

#endif /* !_EXO_SYSCALL_INTERNAL_H_ */
