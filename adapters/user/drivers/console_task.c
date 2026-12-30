#include <stdbool.h>
#include "console_task.h"
#include "console_switch.h"
#include "console_sign_in.h"
#include "console_ring.h"
#include "console/console_log.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* The console task. On a machine with a display it holds the keyboard and the display
 * for the shell, and decides which console the display shows: the shell's, the sign-in
 * console at F11, or a window on the kernel's console log at F12, which is shown only to
 * who has signed in (console_switch.h has the keys and the window's layout,
 * console_sign_in.h the sign-in).
 *
 * It stands between the drivers and the shell and is to each what the other was:
 *
 *   to the input driver it is the consumer of the console input ring, as the shell was;
 *   to the display it is the task that writes the text cells: a PC's adapter memory, or
 *   the frame a display driver draws from, with that driver's doorbell;
 *   to the shell it is an input driver and a display driver. It fills a second ring with
 *   what was typed at the shell's console, and it shares a frame of text cells that the
 *   shell writes, with a doorbell the shell rings when it has.
 *
 * So the shell and the drivers are what they were without it, and the shell is not told
 * of a switch: it writes its cells whether they are shown or not, and they are copied to
 * the display when it rings while its console is shown, and when its console is shown
 * again. Each console has a picture of its own, the shell's cells and the cells this task
 * draws the log's window in, and the display is only ever written by copying one of
 * them, a cell at a time from the first to the last: it never shows a console half
 * cleared.
 *
 * It is handed its capabilities by init, told apart by type, the frames by their order:
 * the operator's account as init read it from the disk (exo_account.h; a frame it only
 * reads once), the input driver's ring, the shell's ring, the shell's cells, and then the display,
 * which is the adapter's own memory (a CAP_MMIO) or a fourth frame with a doorbell; last
 * the right to inspect tasks, which ends the list. With that right, and as root, which a
 * built-in task is, it may read the console log. It makes the doorbell for the shell's
 * cells itself and sends it to init, which passes it on to the shell.
 *
 * The log's window shows the log as it was when it was read: at F12, and again at Enter.
 * Nothing tells this task that the log has grown, and it does not poll. The window is for
 * who has signed in at the sign-in console, with the password of the account the disk was
 * made with; on a disk made without one nobody signs in and the window stays shut. */
#define KEYS_VADDR        USER_CONSOLE_RING_VADDR                    /* the input driver's ring */
#define SHELL_RING_VADDR  (USER_CONSOLE_RING_VADDR + ARCH_PAGE_SIZE) /* the ring the shell reads */
#define DISPLAY_VADDR     USER_VGA_MMIO_VADDR                        /* the cells that are shown */
#define SHELL_CELLS_VADDR (USER_VGA_MMIO_VADDR + ARCH_PAGE_SIZE)     /* the cells the shell writes */
#define LOG_TEXT_VADDR    USER_SCRATCH_VADDR                         /* the log, as last read */
#define LOG_TEXT_FRAMES   (EXO_CONSOLE_LOG_CHARS / ARCH_PAGE_SIZE)
#define LOG_CELLS_VADDR   (LOG_TEXT_VADDR + EXO_CONSOLE_LOG_CHARS)   /* this task's own picture: the log's window, or the sign-in console */
#define ACCOUNT_VADDR     (LOG_CELLS_VADDR + ARCH_PAGE_SIZE)         /* the account, while it is read */
_Static_assert(EXO_CONSOLE_LOG_CHARS % ARCH_PAGE_SIZE == 0, "the log's text fills whole frames");
/* The most capabilities this task holds: those it is handed, two doorbells, and frames. */
#define OWN_CAPS_MAX      24
#define MAX_FRAMES        5
#define INPUT_TIMEOUT_MS  5000U /* for the input driver to say it is there */

static __attribute__((noreturn)) void give_up(const char *why) {
    sys_print(why);
    sys_exit(1);
}

/* Give the input driver that the ring names a capability to ring `bell` when it adds to
 * its ring, as the shell did when it was that ring's consumer. The driver it is given to,
 * or 0 if it could not be given: there is none yet, or it did not take it. */
static exo_task_t give_keys_bell(struct console_ring *keys, cap_id_t bell) {
    exo_task_t producer = console_ring_producer(keys);
    cap_id_t shared = producer ? sys_cap_dup(bell, sys_getpid(), CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) : EXO_INVALID_CAP;
    if (shared == EXO_INVALID_CAP) return 0;
    console_ring_name_bell(keys, shared);
    if (sys_cap_transfer(producer, shared, CAP_RIGHT_WRITE) == 0) return producer;
    sys_cap_revoke(shared);
    return 0;
}

/* Read the log out, as it is now, and set the window on it. A read begins at the oldest
 * character the log still holds, wherever it is asked to begin, and nothing more can be
 * read once a read returns nothing. */
static void read_log(cap_id_t inspect, struct log_window *window) {
    static const char refused[] = "The kernel refused this task the console log.";
    char *text = (char *)LOG_TEXT_VADDR;
    uint64_t position = 0;
    uint32_t length = 0;
    int64_t count = 1;
    while (count > 0 && length < EXO_CONSOLE_LOG_CHARS) {
        uint32_t room = EXO_CONSOLE_LOG_CHARS - length;
        count = sys_console_read(inspect, &position, text + length,
                                 room < SYS_IO_MAX_BYTES ? room : SYS_IO_MAX_BYTES);
        if (count > 0) length += (uint32_t)count;
    }
    if (count < 0) log_window_set(window, refused, sizeof(refused) - 1);
    else log_window_set(window, text, length);
}

/* The shell is gone: have the input driver end, as the shell had it end, and end. The
 * display's driver ends when this task has, because nobody can ring its doorbell then. */
static __attribute__((noreturn)) void end(struct console_ring *keys) {
    console_ring_shut_down(keys);
    /* The driver sleeps until something arrives: send it a capability so it wakes and
     * sees the flag. */
    cap_id_t wake = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    if (wake == EXO_INVALID_CAP || sys_cap_transfer(console_ring_producer(keys), wake, CAP_RIGHT_READ) != 0)
        give_up("[console] ERROR: Could not wake the input driver; it stays until a key comes.\n");
    sys_exit(0);
}

void console_task(void) {
    cap_id_t frames[MAX_FRAMES];
    unsigned frame_count = 0;
    cap_id_t adapter = EXO_INVALID_CAP, display_bell = EXO_INVALID_CAP, inspect = EXO_INVALID_CAP;
    exo_task_t init = 0;
    struct exo_cap_info own[OWN_CAPS_MAX];
    while (inspect == EXO_INVALID_CAP) {
        cap_id_t cap;
        while ((cap = sys_cap_recv_from(EXO_INVALID_CAP, &init)) == EXO_INVALID_CAP) sys_yield();
        enum cap_type type = exo_own_cap_type(cap, own, OWN_CAPS_MAX);
        if (type == CAP_FRAME && frame_count < MAX_FRAMES) frames[frame_count++] = cap;
        else if (type == CAP_MMIO) adapter = cap;
        else if (type == CAP_DOORBELL) display_bell = cap;
        else if (type == CAP_INSPECT) inspect = cap;
        else give_up("[console] ERROR: Handed a capability it cannot identify!\n");
    }
    /* A display is its adapter's memory, or a frame with the doorbell of who draws it. */
    bool drawn = adapter == EXO_INVALID_CAP;
    if (frame_count != (drawn ? 5U : 4U) || drawn != (display_bell != EXO_INVALID_CAP))
        give_up("[console] ERROR: Not handed an account, two rings, the shell's cells and one display!\n");
    if (sys_cap_bind(frames[0], ACCOUNT_VADDR, CAP_RIGHT_READ) != 0 ||
        sys_cap_bind(frames[1], KEYS_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(frames[2], SHELL_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(frames[3], SHELL_CELLS_VADDR, CAP_RIGHT_READ) != 0 ||
        sys_cap_bind(drawn ? frames[4] : adapter, DISPLAY_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        give_up("[console] ERROR: Could not map the account, the rings and the cells.\n");
    /* The account is read once, into this task's own memory, and its frame let go: what a
     * password is checked against is then nobody else's to change. */
    struct exo_account account;
    const struct exo_account *handed = (const struct exo_account *)ACCOUNT_VADDR;
    for (unsigned i = 0; i < EXO_ACCOUNT_SALT_BYTES; i++) account.salt[i] = handed->salt[i];
    for (unsigned i = 0; i < EXO_SHA256_BYTES; i++) account.verifier[i] = handed->verifier[i];
    account.iterations = handed->iterations;
    sys_cap_revoke(frames[0]);
    /* The log's text, and after it one frame for the picture of its window. */
    for (unsigned i = 0; i <= LOG_TEXT_FRAMES; i++) {
        cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (frame == EXO_INVALID_CAP ||
            sys_cap_bind(frame, LOG_TEXT_VADDR + i * ARCH_PAGE_SIZE, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
            give_up("[console] ERROR: No memory for the console log's window.\n");
    }
    struct console_ring *keys = (struct console_ring *)KEYS_VADDR;
    struct console_ring *shell_ring = (struct console_ring *)SHELL_RING_VADDR;
    volatile uint16_t *display = (volatile uint16_t *)DISPLAY_VADDR;
    const volatile uint16_t *shell_cells = (const volatile uint16_t *)SHELL_CELLS_VADDR;
    uint16_t *log_cells = (uint16_t *)LOG_CELLS_VADDR;

    /* The doorbell for the shell's cells: rung, it wakes this task, and its bit among
     * the reasons says so. It goes to init, which sent this task what it has. */
    cap_id_t cells_bell = sys_mailbox_create_doorbell();
    const struct exo_cap_info *bell = cells_bell == EXO_INVALID_CAP ? 0 : exo_own_cap(cells_bell, own, OWN_CAPS_MAX);
    if (!bell) give_up("[console] ERROR: No doorbell for the shell's cells.\n");
    uint64_t shell_wrote = 1ULL << (uint32_t)bell->resource; /* a doorbell's resource: its task and its bit */
    if (sys_cap_transfer(init, cells_bell, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0)
        give_up("[console] ERROR: Could not send the doorbell for the shell's cells.\n");

    /* The doorbell the input driver rings. The driver that holds a capability for it is
     * the ring's producer; when that task is gone the kernel says so at this doorbell's
     * bit, and the next one the ring names is given one (below): init starts an input
     * driver again that has ended. */
    cap_id_t keys_bell = sys_mailbox_create_doorbell();
    bell = keys_bell == EXO_INVALID_CAP ? 0 : exo_own_cap(keys_bell, own, OWN_CAPS_MAX);
    if (!bell) give_up("[console] ERROR: No doorbell for the input driver.\n");
    uint64_t driver_gone = 1ULL << (32 + (uint32_t)bell->resource);
    uint64_t deadline = exo_deadline_ms(INPUT_TIMEOUT_MS);
    while (console_ring_producer(keys) == 0) {
        if (exo_deadline_passed(deadline)) give_up("[console] ERROR: The input driver did not start.\n");
        sys_yield();
    }
    exo_task_t producer = give_keys_bell(keys, keys_bell);
    if (!producer) give_up("[console] ERROR: The input driver did not take the console doorbell.\n");
    bool looking = false; /* for a new input driver, until `deadline` */
    cap_id_t shell_bell = EXO_INVALID_CAP;
    console_ring_announce_producer(shell_ring, (exo_task_t)sys_getpid());

    enum console_shown shown = CONSOLE_SHELL;
    struct log_window log;
    log_window_set(&log, (const char *)LOG_TEXT_VADDR, 0);
    struct sign_in sign;
    sign_in_begin(&sign);
    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. */
        uint64_t reasons = sys_mailbox_take_doorbells();
        bool typed = false, redraw = false;
        exo_task_t sender = 0;
        for (cap_id_t sent; (sent = sys_cap_recv_from(EXO_INVALID_CAP, &sender)) != EXO_INVALID_CAP;) {
            /* The shell's doorbell for what is typed, if the shell names it so. A
             * doorbell from init is a new display driver's, where the display has a
             * driver: init starts one again that has ended, and the new one's doorbell
             * is the one to ring from here on. Anything else was sent to wake this task.
             * Only the last of each is kept. */
            cap_id_t unused = sent;
            if (sent == console_ring_bell(shell_ring)) {
                unused = shell_bell;
                shell_bell = sent;
                typed = true; /* rung once below: what the ring held before it came was unannounced */
            } else if (sender == init && display_bell != EXO_INVALID_CAP &&
                       exo_own_cap_type(sent, own, OWN_CAPS_MAX) == CAP_DOORBELL) {
                unused = display_bell;
                display_bell = sent;
                redraw = true;
            }
            if (unused != EXO_INVALID_CAP) sys_cap_revoke(unused);
        }
        /* The input driver is gone, or the ring names another than the one that has this
         * task's doorbell: the new one is given one. Until it is there this task looks
         * again each time round, without sleeping, for as long as a driver is given to
         * start at boot; after that it sleeps, and still looks whenever it wakes. */
        if (reasons & driver_gone) {
            looking = true;
            deadline = exo_deadline_ms(INPUT_TIMEOUT_MS);
        }
        if (console_ring_producer(keys) != producer) {
            exo_task_t given = give_keys_bell(keys, keys_bell);
            if (given) {
                producer = given;
                looking = false;
            }
        }
        if (looking && exo_deadline_passed(deadline)) looking = false;
        /* The shell says it is ending, or a task that could ring for its cells is gone
         * (the reasons' upper half): there is no shell to be a console for. */
        if (console_ring_is_shut_down(shell_ring) || ((reasons >> 32) & shell_wrote)) end(keys);

        for (char ch; console_ring_take(keys, &ch);) {
            enum console_action action = console_key_action(shown, sign.signed_in, ch);
            switch (action) {
            case CONSOLE_TYPE:
                if (console_ring_put(shell_ring, ch)) typed = true;
                break;
            case CONSOLE_OPEN_SIGN_IN:
                shown = CONSOLE_SIGN_IN;
                sign_in_open(&sign, &account);
                redraw = true;
                break;
            case CONSOLE_SIGN_OUT:
                shown = CONSOLE_SIGN_IN;
                sign_in_out(&sign);
                redraw = true;
                break;
            case CONSOLE_PASSWORD_CHAR:
                sign_in_type(&sign, ch);
                redraw = true;
                break;
            case CONSOLE_PASSWORD_ERASE:
                sign_in_erase(&sign);
                redraw = true;
                break;
            case CONSOLE_PASSWORD_ENTER:
                sign_in_enter(&sign, &account, sys_ticks(), EXO_TICK_HZ);
                redraw = true;
                break;
            case CONSOLE_OPEN_LOG:
            case CONSOLE_READ_LOG:
                shown = CONSOLE_LOG;
                read_log(inspect, &log);
                redraw = true;
                break;
            case CONSOLE_SCROLL_UP:
            case CONSOLE_SCROLL_DOWN:
                log_window_scroll(&log, action == CONSOLE_SCROLL_UP);
                redraw = true;
                break;
            case CONSOLE_BACK_TO_SHELL:
                shown = CONSOLE_SHELL;
                sign_in_forget(&sign);
                redraw = true;
                break;
            case CONSOLE_DROP:
                break;
            }
        }
        if (typed && shell_bell != EXO_INVALID_CAP) sys_mailbox_ring(shell_bell);

        /* The shell's cells go to the display when the shell has written while its
         * console is shown, and when its console is shown again; while another console
         * is shown the shell's ring is taken and nothing is drawn for it. */
        if (redraw || (shown == CONSOLE_SHELL && (reasons & shell_wrote))) {
            if (shown == CONSOLE_LOG) log_window_draw(&log, log_cells);
            if (shown == CONSOLE_SIGN_IN) sign_in_draw(&sign, log_cells);
            console_show_cells(display, shown == CONSOLE_SHELL ? shell_cells : log_cells);
            if (display_bell != EXO_INVALID_CAP) sys_mailbox_ring(display_bell);
        }
        if (looking) sys_yield();
        else if (sys_mailbox_wait(true) != 0) sys_exit(1);
    }
}
