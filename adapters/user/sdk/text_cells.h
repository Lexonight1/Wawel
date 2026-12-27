#ifndef _EXO_TEXT_CELLS_H_
#define _EXO_TEXT_CELLS_H_

/* A display of text: 80 columns by 25 rows of cells, each cell 16 bits, the character in
 * the low byte and its colours in the high one (ink in the low four bits, paper in the
 * next three), as a PC's VGA adapter has them. The task that prints (the shell) writes
 * cells and nothing else.
 *
 * On a PC the cells are the adapter's own memory, handed over as a CAP_MMIO, and what is
 * written is on the screen. On a machine whose display is a grid of pixels the cells are
 * a frame of RAM, handed over as a CAP_FRAME together with a doorbell: a display driver
 * task shares the frame, and draws the cells that changed each time the doorbell rings. */
#define TEXT_COLUMNS 80
#define TEXT_ROWS    25

#endif /* !_EXO_TEXT_CELLS_H_ */
