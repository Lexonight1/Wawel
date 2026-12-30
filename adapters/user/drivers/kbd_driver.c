#include <stdbool.h>
#include "kbd_driver.h"
#include "console_ring.h"
#include "keymap.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* A scan code with this bit set says its key came up. */
#define SCANCODE_RELEASED 0x80U

void kbd_driver_task(void) {
    bool lshift = false;
    bool rshift = false;

    /* 1. Receive delegated CAP_IRQ 1 (PS/2 Keyboard) */
    cap_id_t irq_cap = EXO_INVALID_CAP;
    while ((irq_cap = sys_cap_recv()) == EXO_INVALID_CAP) {
        sys_yield();
    }

    /* 2. Receive shared ring-buffer capability and bind at USER_CONSOLE_RING_VADDR */
    cap_id_t ring_cap = EXO_INVALID_CAP;
    while ((ring_cap = sys_cap_recv()) == EXO_INVALID_CAP) {
        sys_yield();
    }
    if (sys_cap_bind(ring_cap, USER_CONSOLE_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_exit(1);
    }

    struct console_ring *ring = (struct console_ring *)USER_CONSOLE_RING_VADDR;

    /* 2b. A doorbell of the task that started this one, which it never rings: holding it
     *     is how that task learns that this one has ended (driver_supervise.h). An end
     *     in order gives it back first. */
    cap_id_t watch = EXO_INVALID_CAP;
    while ((watch = sys_cap_recv()) == EXO_INVALID_CAP) {
        sys_yield();
    }

    /* 3. Sleep until IRQ 1 fires or the consumer sends something: no polling. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    cap_id_t consumer_bell = EXO_INVALID_CAP;
    console_ring_announce_producer(ring, (exo_task_t)sys_getpid());
    /* The controller may hold a byte from before this task was started, if a driver
     * before it ended with one unread; it interrupts again only once that is taken. So
     * the first look at the controller waits for no interrupt. */
    bool first_look = true;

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
            sys_cap_revoke(watch);
            sys_cap_revoke(ring_cap);
            sys_cap_revoke(irq_cap);
            sys_exit(0);
        }

        int64_t pending = sys_irq_wait(irq_cap);
        if (pending < 0) {
            sys_cap_revoke(ring_cap);
            sys_exit(1); /* Capability revoked or invalid */
        }
        if (pending == 0 && !first_look) {
            if (sys_mailbox_wait(true) != 0) sys_exit(1);
            continue;
        }
        first_look = false;

        bool added = false;
        for (;;) {
            int64_t status = sys_port_in8(irq_cap, 0x64);
            if (status < 0) {
                sys_cap_revoke(ring_cap);
                sys_exit(1);
            }
            if ((status & 0x01) == 0) {
                break;
            }

            int64_t raw_sc = sys_port_in8(irq_cap, 0x60);
            if (raw_sc < 0) {
                sys_cap_revoke(ring_cap);
                sys_exit(1);
            }
            uint8_t sc = (uint8_t)raw_sc;

            bool pressed = !(sc & SCANCODE_RELEASED);
            uint8_t key = sc & (uint8_t)~SCANCODE_RELEASED;
            if (key == KEYMAP_LEFT_SHIFT)  { lshift = pressed; continue; }
            if (key == KEYMAP_RIGHT_SHIFT) { rshift = pressed; continue; }
            if (!pressed) continue;

            char ch = keymap_char(key, lshift || rshift);
            if (ch != 0 && console_ring_put(ring, ch)) added = true;
        }
        if (added && consumer_bell != EXO_INVALID_CAP) sys_mailbox_ring(consumer_bell);
    }
}
