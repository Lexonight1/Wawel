#ifndef _EXO_TEXT_CELLS_H_
#define _EXO_TEXT_CELLS_H_

/* A display of text: 80 columns by 25 rows of cells, each cell 16 bits, the character in
 * the low byte and its colours in the high one (ink in the low four bits, paper in the
 * next three), as a PC's VGA adapter has them.
 *
 * The display's own cells are, on a PC, the adapter's memory (a CAP_MMIO), and what is
 * written there is on the screen; on a machine whose display is a grid of pixels they
 * are a frame of RAM with a doorbell, and a display driver task draws the cells that
 * changed each time the doorbell rings. The console task (drivers/console_task.c) holds
 * them, whichever they are.
 *
 * The task that prints (the shell) has cells of its own: a frame of RAM, handed over as
 * a CAP_FRAME together with a doorbell. It writes cells and rings, and nothing else; the
 * console task copies them to the display while the shell's console is the one shown. */
#define TEXT_COLUMNS 80
#define TEXT_ROWS    25

#endif /* !_EXO_TEXT_CELLS_H_ */
