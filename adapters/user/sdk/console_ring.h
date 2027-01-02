#ifndef _EXO_CONSOLE_RING_H_
#define _EXO_CONSOLE_RING_H_

#include <stdbool.h>
#include <stdint.h>
#include "cap.h"
#include "exo_shared_cap.h"

#define CONSOLE_RING_SIZE 256

/* The console's input: characters from whatever device this machine types on, to the
 * shell. One shared 4 KiB frame mapped into the producer (the input driver: the PS/2
 * keyboard driver on a PC) and the consumer. Nothing here says what the device is: a
 * driver for any other one fills the same ring. On a machine with a display there are
 * two such rings, with the console task (drivers/console_task.c) between them: it is the
 * consumer of the input driver's and the producer of the one the shell reads. Without a
 * display the shell reads the input driver's. */
struct console_ring {
    uint32_t head;               /* Written only by the producer */
    uint32_t tail;               /* Written only by the consumer */
    /* The handshake, read and written only through the functions below. Neither side
     * polls: the producer publishes its task ID; the consumer sends it a doorbell and
     * names it here; the producer rings it after adding characters. To make the
     * producer look at `shutdown`, the consumer sends it any capability. */
    uint32_t   shutdown;         /* Set to 1 by the consumer when it exits */
    exo_task_t producer_tid;     /* 0 until the producer is ready */
    struct exo_shared_cap consumer_bell;
    char       buf[CONSOLE_RING_SIZE];
};

/* What the ring carries. A byte below 0x80 is a character that was typed. A byte from
 * 0x80 up is a key that types none and means something to the console all the same; only
 * a keyboard has such keys, and a producer that reads bytes from elsewhere (a serial
 * port) puts none of them in. The task that holds the keyboard and the display for the
 * shell acts on them (adapters/user/drivers/console_task.c); a consumer that knows no
 * use for a key drops it. */
enum console_key {
    CONSOLE_KEY_F10 = 0x80,
    CONSOLE_KEY_F11,
    CONSOLE_KEY_F12,
    CONSOLE_KEY_PAGE_UP,
    CONSOLE_KEY_PAGE_DOWN,
};
static inline bool console_ring_is_key(char ch) {
    return (uint8_t)ch >= 0x80;
}

/* The two ends run on different CPUs with nothing but this page between them. Each
 * publishes its own index with a release store, after the byte it covers is in place,
 * and reads the other's with an acquire load: on a CPU that reorders stores (RISC-V,
 * ARM) the reader then cannot see an index before the byte behind it. An index is taken
 * modulo the size wherever it is used, so a peer that writes nonsense into the page
 * cannot send the other end outside the buffer. */

/* The handshake fields cross the same gap: each is written once by one end with a
 * release store and read by the other with an acquire load. They used to be `volatile`
 * alone, which orders nothing between two CPUs; a syscall happened to lie between each
 * write and its read. */
static inline void console_ring_announce_producer(struct console_ring *ring, exo_task_t tid) {
    __atomic_store_n(&ring->producer_tid, tid, __ATOMIC_RELEASE);
}
static inline exo_task_t console_ring_producer(const struct console_ring *ring) {
    return __atomic_load_n(&ring->producer_tid, __ATOMIC_ACQUIRE);
}
static inline void console_ring_name_bell(struct console_ring *ring, cap_id_t bell) {
    exo_shared_cap_name(&ring->consumer_bell, bell);
}
static inline cap_id_t console_ring_bell(const struct console_ring *ring) {
    return exo_shared_cap_read(&ring->consumer_bell);
}
static inline void console_ring_shut_down(struct console_ring *ring) {
    __atomic_store_n(&ring->shutdown, 1, __ATOMIC_RELEASE);
}
static inline bool console_ring_is_shut_down(const struct console_ring *ring) {
    return __atomic_load_n(&ring->shutdown, __ATOMIC_ACQUIRE) != 0;
}

/* Producer: add one character. False if the ring is full. */
static inline bool console_ring_put(struct console_ring *ring, char ch) {
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED) % CONSOLE_RING_SIZE;
    uint32_t next = (head + 1) % CONSOLE_RING_SIZE;
    if (next == __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE) % CONSOLE_RING_SIZE) return false;
    ring->buf[head] = ch;
    __atomic_store_n(&ring->head, next, __ATOMIC_RELEASE);
    return true;
}

/* Consumer: take the oldest character. False if the ring is empty. */
static inline bool console_ring_take(struct console_ring *ring, char *ch) {
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED) % CONSOLE_RING_SIZE;
    if (tail == __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE) % CONSOLE_RING_SIZE) return false;
    *ch = ring->buf[tail];
    __atomic_store_n(&ring->tail, (tail + 1) % CONSOLE_RING_SIZE, __ATOMIC_RELEASE);
    return true;
}

#endif /* !_EXO_CONSOLE_RING_H_ */
