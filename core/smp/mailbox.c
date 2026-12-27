/* The per-CPU mailbox has no user yet. It is compiled only into the build that tests it
 * (-DEXO_MAILBOX_TEST), so that the normal kernel carries no code nothing calls. */
#ifdef EXO_MAILBOX_TEST
#include "mailbox.h"
#include "smp.h"

enum { SLOT_EMPTY, SLOT_WRITING, SLOT_READY };

struct mailbox_slot {
    uint32_t state;
    uint32_t type;
    uint64_t value;
};

static struct mailbox_slot inboxes[EXO_MAX_CPUS][EXO_MAX_CPUS];
static core_message_handler_t message_handler;

void core_mailbox_init(core_message_handler_t handler) {
    message_handler = handler;
}

enum core_message_result core_mailbox_send(uint32_t target, uint32_t type, uint64_t value) {
    uint32_t source = arch_cpu_id();
    if (source >= EXO_MAX_CPUS || target >= EXO_MAX_CPUS) return CORE_MESSAGE_INVALID_CPU;
    if (!arch_cpu_online(target)) return CORE_MESSAGE_OFFLINE;

    struct mailbox_slot *slot = &inboxes[target][source];
    uint32_t expected = SLOT_EMPTY;
    if (!__atomic_compare_exchange_n(&slot->state, &expected, SLOT_WRITING, false,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        return CORE_MESSAGE_FULL;
    }

    slot->type = type;
    slot->value = value;
    __atomic_store_n(&slot->state, SLOT_READY, __ATOMIC_RELEASE);
    if (target != source) arch_send_ipi(target, EXO_IPI_MAILBOX);
    return CORE_MESSAGE_SENT;
}

bool core_mailbox_receive(struct core_message *message) {
    uint32_t cpu = arch_cpu_id();
    if (cpu >= EXO_MAX_CPUS || !message) return false;

    for (uint32_t source = 0; source < EXO_MAX_CPUS; source++) {
        struct mailbox_slot *slot = &inboxes[cpu][source];
        if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) != SLOT_READY) continue;

        message->source = source;
        message->type = slot->type;
        message->value = slot->value;
        __atomic_store_n(&slot->state, SLOT_EMPTY, __ATOMIC_RELEASE);
        return true;
    }
    return false;
}

void core_mailbox_dispatch(void) {
    if (!message_handler) return;
    struct core_message message;
    while (core_mailbox_receive(&message)) message_handler(&message);
}
#endif /* EXO_MAILBOX_TEST */
