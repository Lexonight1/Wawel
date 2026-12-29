# Several consoles on one text display: how others do it

Looked up on 2026-12-28, before designing stage 2 of the consoles (a window on the console
log behind F12, a sign-in console behind F11, the shell's console in front). The
question: one keyboard and one 80×25 display, several things that each want to be typed
at and to print; who keeps each one's picture, who decides which is shown, and where a
key that switches is caught. Three systems, each quoted from its own source; the quotes
are short and exact. A fourth, Fuchsia's virtual console, was fetched and says nothing on
the question (below).

## HelenOS: a console server in user space

`uspace/srv/hid/console/console.c`
(https://raw.githubusercontent.com/HelenOS/helenos/master/uspace/srv/hid/console/console.c,
BSD 3-Clause, read from the file's own header). HelenOS is a microkernel system; the
server is an ordinary task between an input server and an output server.

* Each console has a picture of its own, a grid of character cells that the server shares
  with the output server: in `console_t`, `chargrid_t *frontbuf;    /**< Front buffer */`,
  made with `chargrid_create(cols, rows, CHARGRID_FLAG_SHARED);`, and an input queue of
  its own, `prodcons_t input_pc;  /**< Incoming console events */`.
* One of them is shown: `static console_t *active_console = &consoles[0];`. A client
  that writes to a console changes its grid whether or not it is shown; the output is
  told only for the one that is: `if ((active) && (cons == active_console)) {` followed
  by `output_update(output_sess, cons->fbid);`.
* The switch is caught by the server, on the key, before any client sees it, and every
  other key goes to the console that is shown:
  `/* Switch console on Alt+Fn or Shift+Fn */` … `cons_switch(key - KC_F1);` and
  otherwise `console_queue_cons_event(active_console, &event);`.
* Switching is choosing another grid and having all of it drawn:
  `active_console = cons;` and then `cons_damage(cons);`.
* One key past the last console is the kernel's own console: "The first undefined index
  is reserved for switching to the kernel console." The server then steps aside
  (`if (console_kcon()) active = false;`) and takes the display back when the input
  server tells it (`output_claim(output_sess); cons_damage(active_console);`).

## MINIX 3: consoles in the terminal driver, switched by the adapter

`minix/drivers/tty/tty/arch/i386/console.c`
(https://raw.githubusercontent.com/Stichting-MINIX-Research-Foundation/minix/master/minix/drivers/tty/tty/arch/i386/console.c;
the file carries no licence line and the repository's licence file was not read).

* Every console's picture is in the adapter's own memory, each in a part of it:
  "There can be as many consoles as video memory allows." (`nr_cons = vid_size /
  scr_size;`), with `unsigned c_start;		/* start of video memory of this console */`
  and `unsigned c_limit;		/* limit of this console's video memory */`.
* Switching copies nothing. The adapter is told where the picture it shows begins:
  `select_console()` is `ccurrent = cons_line;`, `curcons = &cons_table[cons_line];`,
  `UPDATE_CURSOR(curcons, curcons->c_cur);` and `UPDATE_ORIGIN(curcons, curcons->c_org);`,
  the last of which writes the adapter's start-address register
  (`set_6845(VID_ORG, ccons->c_org);`). The file's opening comment: "Moving the origin
  is a fast way to scroll the screen."
* This is a PC's way: it needs an adapter with more memory than one screen and a
  register that says where the screen starts. A display that is a grid of pixels has
  neither.

## Linux: virtual terminals in the kernel

`drivers/tty/vt/vt.c` and `drivers/tty/vt/keyboard.c`
(https://raw.githubusercontent.com/torvalds/linux/master/drivers/tty/vt/vt.c and
`.../keyboard.c`, GPL-2.0: read for the design, nothing of it is copied).

* Every terminal has a buffer of cells in RAM, `vc->vc_screenbuf =
  kzalloc(vc->vc_screenbuf_size, GFP_KERNEL);`, and a pointer to where its cells are
  now, which is that buffer unless the terminal is shown and the display driver offers
  its own memory: in `set_origin()`, `if (!con_is_visible(vc) ||
  !vc->vc_sw->con_set_origin || !vc->vc_sw->con_set_origin(vc))` then
  `vc->vc_origin = (unsigned long)vc->vc_screenbuf;`.
* A switch saves the old terminal's picture and draws the new one's whole buffer:
  in `redraw_screen()`, `save_screen(old_vc); set_origin(old_vc);` and then
  `do_update_region(vc, vc->vc_origin, vc->vc_screenbuf_size / 2);`.
* The key is caught in the keyboard code, by the key map, and never reaches a program:
  `static void k_cons(struct vc_data *vc, unsigned char value, char up_flag)` is
  `if (up_flag) return;` and `set_console(value);`.

## Fuchsia: read, and it does not say

`src/bringup/bin/virtcon/README.md`
(https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/bringup/bin/virtcon/README.md).
It says what the program is, "Virtcon is the system terminal.", and that it is a program
of its own, "written in Rust and powered by Carnelian". It says nothing about how it
switches or what its first console shows. That one of its consoles shows the kernel's
log is recalled, not read: the kernel's command-line document was fetched too and has no
line about it.

## What the three agree on

1. **A picture for every console, kept whether or not it is shown.** HelenOS and Linux
   keep it in RAM and copy the shown one to the display; MINIX keeps all of them in the
   adapter and moves the adapter's start. Nobody redraws a console from its history.
2. **One place holds the keyboard and the display, and it is neither of the programs
   typed at.** The key that switches is taken there and goes no further; every other
   key goes to the console that is shown.
3. **A program writes its console the same way whether or not it is shown.** It is not
   told about a switch.

Where they differ is where that one place is: in the kernel (Linux), in the terminal
driver (MINIX), or in a task of its own between the input and the output drivers
(HelenOS). And HelenOS has what was wanted here: one key that shows the
kernel's console instead of a program's.

## What this system does (decided 2026-12-28)

Four questions were decided, and stage 2 was built to the decisions:

1. A task of its own holds the keyboard and the display, as HelenOS's console server does: the console task (`adapters/user/drivers/console_task.c`), built into the kernel's image and started by init on a machine with a display. It is not init, and not the shell.
2. It reads the console log with a second right to inspect tasks, which the kernel mints at boot for init to hand on. The right stays one that cannot be copied.
3. The window on the log (F12) is open to whoever is at the keyboard until there is a way to sign in (F11, stage 3).
4. The window shows the log as it was when read, at F12 and again at Enter, with Page Up and Page Down to scroll. No kernel mechanism tells the task that the log has grown.

What was taken from the three systems: every console keeps its own picture whether or not it is shown (the shell's cells; the cells the window is drawn in), one place holds the keyboard and the display and catches the switching key, and a program is not told of a switch. What was not: more than two consoles, a console for each program, and Linux's trick of pointing the adapter at another part of its memory (MINIX 3's too); here the shown console is copied to the display, 4,000 bytes, because on two of the three machines the display is a driver task that draws from one frame.

`adapters/user/drivers/console_task.c` says how it works, `TESTING.md` has the tests.
