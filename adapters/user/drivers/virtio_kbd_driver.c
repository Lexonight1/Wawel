#include <stdbool.h>
#include "virtio_kbd_driver.h"
#include "virtio_kbd.h"
#include "console_ring.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* The console's input on a machine with a virtio keyboard. It fills the console input
 * ring as the PS/2 keyboard driver does on a PC: it sleeps until the keyboard's interrupt
 * line fires, takes every event the device has handed back, puts what was typed into the
 * ring, and rings the shell's doorbell.
 *
 * It is handed four capabilities, told apart by type: the keyboard's interrupt line, the
 * page of its registers, and two frames, which come in this order: the producer's end of
 * the console input ring, then the frame for the device's event queue. The boot code
 * keeps a reference of its own to the second, so that a device this task leaves running
 * never writes into memory that has gone to someone else. */
#define REGISTERS_VADDR USER_SCRATCH_VADDR /* where this task maps the registers */
#define QUEUE_VADDR     (USER_SCRATCH_VADDR + ARCH_PAGE_SIZE)

static __attribute__((noreturn)) void give_up(const char *why) {
    sys_print(why);
    sys_exit(1);
}

void virtio_kbd_driver_task(void) {
    cap_id_t irq_cap = EXO_INVALID_CAP, device_cap = EXO_INVALID_CAP;
    cap_id_t ring_cap = EXO_INVALID_CAP, queue_cap = EXO_INVALID_CAP;
    uint64_t queue_phys = 0, device_phys = 0;
    while (irq_cap == EXO_INVALID_CAP || device_cap == EXO_INVALID_CAP || queue_cap == EXO_INVALID_CAP) {
        struct exo_cap_info own[8];
        cap_id_t cap;
        while ((cap = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
        const struct exo_cap_info *info = exo_own_cap(cap, own, sizeof(own) / sizeof(own[0]));
        switch (info ? (enum cap_type)info->type : CAP_NONE) {
        case CAP_IRQ:  irq_cap = cap; break;
        case CAP_MMIO:
            device_cap = cap;
            device_phys = info->resource; /* where the registers are: not always a page's start */
            break;
        case CAP_FRAME:
            if (ring_cap == EXO_INVALID_CAP) {
                ring_cap = cap;
            } else {
                queue_cap = cap;
                queue_phys = info->resource; /* a frame's resource is its physical address */
            }
            break;
        default:
            give_up("[virtio keyboard] ERROR: Handed a capability it cannot identify!\n");
        }
    }
    if (sys_cap_bind(ring_cap, USER_CONSOLE_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(device_cap, REGISTERS_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(queue_cap, QUEUE_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) sys_exit(1);
    struct console_ring *ring = (struct console_ring *)USER_CONSOLE_RING_VADDR;
    volatile uint32_t *registers = exo_registers_at(REGISTERS_VADDR, device_phys);

    /* Sleep until the line fires or the consumer sends something: no polling. The line is
     * bound before the device is started, so no interrupt of its goes unseen. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    struct virtio_kbd kbd;
    if (!virtio_kbd_start(&kbd, registers, (struct virtio_queue_frame *)QUEUE_VADDR, queue_phys))
        give_up("[virtio keyboard] ERROR: The input device is not a keyboard this driver can drive.\n");
    cap_id_t consumer_bell = EXO_INVALID_CAP;
    console_ring_announce_producer(ring, (exo_task_t)sys_getpid());

    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. */
        sys_mailbox_take_doorbells();
        for (cap_id_t sent; (sent = sys_cap_recv()) != EXO_INVALID_CAP;) {
            if (sent == console_ring_bell(ring)) consumer_bell = sent;
            else sys_cap_revoke(sent);
        }
        if (console_ring_is_shut_down(ring)) {
            /* Stop the device before giving up what it uses. */
            bool stopped = virtio_device_reset(registers);
            sys_cap_revoke(ring_cap);
            sys_cap_revoke(device_cap);
            sys_cap_revoke(irq_cap);
            sys_exit(stopped ? 0 : 1);
        }

        int64_t pending = sys_irq_wait(irq_cap);
        if (pending < 0) sys_exit(1); /* the capability was revoked */
        if (pending == 0) {
            if (sys_mailbox_wait(true) != 0) sys_exit(1);
            continue;
        }

        enum virtio_kbd_result result = virtio_kbd_serve(&kbd, ring);
        if (result == VIRTIO_KBD_BROKEN) {
            virtio_device_reset(registers);
            give_up("[virtio keyboard] ERROR: The device returned a buffer it was never given.\n");
        }
        /* The device's interrupt is acknowledged, so its line has dropped: let it
         * interrupt again. An event that came since raises it at once. */
        if (sys_irq_done(irq_cap) != 0) sys_exit(1);
        if (result == VIRTIO_KBD_TYPED && consumer_bell != EXO_INVALID_CAP) sys_mailbox_ring(consumer_bell);
    }
}
