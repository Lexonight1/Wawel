#ifndef _CORE_SMP_MAILBOX_H_
#define _CORE_SMP_MAILBOX_H_

#include <stdbool.h>
#include <stdint.h>

struct core_message {
    uint32_t source;
    uint32_t type;
    uint64_t value;
};

enum core_message_result {
    CORE_MESSAGE_SENT,
    CORE_MESSAGE_INVALID_CPU,
    CORE_MESSAGE_OFFLINE,
    CORE_MESSAGE_FULL
};

typedef void (*core_message_handler_t)(const struct core_message *message);

/*
 * Register once before starting APs. The handler runs without the kernel lock
 * in interrupt context, must not block, and must not access state protected by
 * that lock. Without a handler, messages remain pending for polling.
 */
void core_mailbox_init(core_message_handler_t handler);
/* One outstanding message per source/target pair. Self-sends require polling. */
enum core_message_result core_mailbox_send(uint32_t target, uint32_t type, uint64_t value);
/* Only the target CPU may receive; disable interrupts to prevent reentry. */
bool core_mailbox_receive(struct core_message *message);
void core_mailbox_dispatch(void);

#endif
