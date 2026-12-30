#include <stdbool.h>
#include "virtio_kbd_driver.h"
#include "virtio_kbd.h"
#include "console_ring.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* The console's input on a machine with a virtio keyboard. It fills the console input
 * ring as the PS/2 keyboard driver does on a PC: it sleeps until the keyboard's interrupt
 * line fires, takes every event the device has handed back, puts what was typed into the
 * ring, and rings the consumer's doorbell.
 *
 * It is handed four capabilities, told apart by type: the keyboard's interrupt line, the
 * device's queue, which the kernel keeps (ports/outbound/device_queue.h), the producer's
 * end of the console input ring, and a doorbell of the task that started it, which it
 * never rings: holding it is how that task learns that this one has ended
 * (driver_supervise.h). It maps no register of the device. The
 * memory for the device's events is a frame of its own, which the kernel pins while the
 * device holds a buffer in it. */
#define EVENTS_VADDR USER_SCRATCH_VADDR /* where this task maps the frame for the device's events */

static __attribute__((noreturn)) void give_up(const char *why) {
    sys_print(why);
    sys_exit(1);
}

void virtio_kbd_driver_task(void) {
    cap_id_t irq_cap = EXO_INVALID_CAP, queue_cap = EXO_INVALID_CAP, ring_cap = EXO_INVALID_CAP;
    cap_id_t watch = EXO_INVALID_CAP;
    while (irq_cap == EXO_INVALID_CAP || queue_cap == EXO_INVALID_CAP || ring_cap == EXO_INVALID_CAP ||
           watch == EXO_INVALID_CAP) {
        struct exo_cap_info own[8];
        cap_id_t cap;
        while ((cap = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
        switch (exo_own_cap_type(cap, own, sizeof(own) / sizeof(own[0]))) {
        case CAP_IRQ:          irq_cap = cap; break;
        case CAP_DEVICE_QUEUE: queue_cap = cap; break;
        case CAP_FRAME:        ring_cap = cap; break;
        case CAP_DOORBELL:     watch = cap; break;
        default:
            give_up("[virtio keyboard] ERROR: Handed a capability it cannot identify!\n");
        }
    }
    cap_id_t events_cap = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (events_cap == EXO_INVALID_CAP ||
        sys_cap_bind(events_cap, EVENTS_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(ring_cap, USER_CONSOLE_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) sys_exit(1);
    struct console_ring *ring = (struct console_ring *)USER_CONSOLE_RING_VADDR;

    /* Sleep until the line fires or the consumer sends something: no polling. The line is
     * bound before the device is started, so no interrupt of its goes unseen. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    struct virtio_kbd kbd;
    if (!virtio_kbd_start(&kbd, queue_cap, (volatile struct virtio_input_event *)EVENTS_VADDR))
        give_up("[virtio keyboard] ERROR: The input device is not a keyboard this driver can drive.\n");
    /* The line may be held back from before this task was started, if a driver before it
     * ended between an interrupt and saying it had served it. */
    if (sys_irq_done(irq_cap) != 0) sys_exit(1);
    cap_id_t consumer_bell = EXO_INVALID_CAP;
    console_ring_announce_producer(ring, (exo_task_t)sys_getpid());

    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. */
        sys_mailbox_take_doorbells();
        for (cap_id_t sent; (sent = sys_cap_recv()) != EXO_INVALID_CAP;) {
            if (sent == console_ring_bell(ring)) {
                /* What was put in the ring before the doorbell came was put there
                 * unannounced: ring once now, or it waits for the next key. */
                consumer_bell = sent;
                sys_mailbox_ring(consumer_bell);
            } else {
                sys_cap_revoke(sent);
            }
        }
        if (console_ring_is_shut_down(ring)) {
            /* Stop the device before giving up what it uses. */
            bool stopped = sys_queue_end(queue_cap) == 0;
            sys_cap_revoke(watch); /* an end in order: nobody is to start this task again */
            sys_cap_revoke(ring_cap);
            sys_cap_revoke(queue_cap);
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
            sys_queue_end(queue_cap);
            give_up("[virtio keyboard] ERROR: The device returned a buffer it was never given.\n");
        }
        /* The device's interrupt is acknowledged, so its line has dropped: let it
         * interrupt again. An event that came since raises it at once. */
        if (sys_irq_done(irq_cap) != 0) sys_exit(1);
        if (result == VIRTIO_KBD_TYPED && consumer_bell != EXO_INVALID_CAP) sys_mailbox_ring(consumer_bell);
    }
}
