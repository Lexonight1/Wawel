#include <stdbool.h>
#include "uart_driver.h"
#include "console_ring.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* The console's input on a machine whose console is a serial port. It fills the console
 * input ring from the receiver of a 16550 UART, as the PS/2 keyboard driver does on a PC:
 * it sleeps until the UART's interrupt line fires, takes every byte the UART holds, and
 * rings the shell's doorbell. The kernel writes its own output to the same port through
 * the firmware and never reads it.
 *
 * It is handed three capabilities, told apart by type: the UART's interrupt line, the
 * producer's end of the ring, and the page of the UART's registers. */
#define UART_VADDR USER_SCRATCH_VADDR /* where this task maps the registers */

enum {
    UART_RECEIVE = 0,     /* read: the oldest byte received */
    UART_INT_ENABLE = 1,
    UART_LINE_STATUS = 5,
};
#define UART_INT_RECEIVED 0x01 /* interrupt while a received byte waits */
#define UART_DATA_READY   0x01 /* line status: a received byte waits */

/* What a terminal sends, as the shell expects it: Enter arrives as a carriage return
 * and Backspace as DEL. */
static char from_terminal(uint8_t byte) {
    if (byte == '\r') return '\n';
    if (byte == 0x7F) return '\b';
    return (char)byte;
}

void uart_driver_task(void) {
    cap_id_t irq_cap = EXO_INVALID_CAP, ring_cap = EXO_INVALID_CAP, uart_cap = EXO_INVALID_CAP;
    while (irq_cap == EXO_INVALID_CAP || ring_cap == EXO_INVALID_CAP || uart_cap == EXO_INVALID_CAP) {
        struct exo_cap_info own[8];
        cap_id_t cap;
        while ((cap = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
        switch (exo_own_cap_type(cap, own, sizeof(own) / sizeof(own[0]))) {
        case CAP_IRQ:   irq_cap = cap; break;
        case CAP_FRAME: ring_cap = cap; break;
        case CAP_MMIO:  uart_cap = cap; break;
        default:
            sys_print("[uart driver] ERROR: Handed a capability it cannot identify!\n");
            sys_exit(1);
        }
    }
    if (sys_cap_bind(ring_cap, USER_CONSOLE_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(uart_cap, UART_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) sys_exit(1);
    struct console_ring *ring = (struct console_ring *)USER_CONSOLE_RING_VADDR;
    volatile uint8_t *uart = (volatile uint8_t *)UART_VADDR;

    /* Sleep until the line fires or the consumer sends something: no polling. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    cap_id_t consumer_bell = EXO_INVALID_CAP;
    console_ring_announce_producer(ring, (exo_task_t)sys_getpid());
    uart[UART_INT_ENABLE] = UART_INT_RECEIVED;

    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. */
        sys_mailbox_take_doorbells();
        for (cap_id_t sent; (sent = sys_cap_recv()) != EXO_INVALID_CAP;) {
            if (sent == console_ring_bell(ring)) consumer_bell = sent;
            else sys_cap_revoke(sent);
        }
        if (console_ring_is_shut_down(ring)) {
            uart[UART_INT_ENABLE] = 0;
            sys_cap_revoke(ring_cap);
            sys_cap_revoke(uart_cap);
            sys_cap_revoke(irq_cap);
            sys_exit(0);
        }

        int64_t pending = sys_irq_wait(irq_cap);
        if (pending < 0) sys_exit(1); /* the capability was revoked */
        if (pending == 0) {
            if (sys_mailbox_wait(true) != 0) sys_exit(1);
            continue;
        }

        bool added = false;
        while (uart[UART_LINE_STATUS] & UART_DATA_READY)
            if (console_ring_put(ring, from_terminal(uart[UART_RECEIVE]))) added = true;
        /* The UART holds nothing more, so its line has dropped: let it interrupt again.
         * A byte that arrived since the last look raises it at once. */
        if (sys_irq_done(irq_cap) != 0) sys_exit(1);
        if (added && consumer_bell != EXO_INVALID_CAP) sys_mailbox_ring(consumer_bell);
    }
}
