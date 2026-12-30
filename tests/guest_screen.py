"""What a guest's display of text shows, read back from the emulator as rows of text.

A PC's display is its adapter's text cells, which are memory: they are read as they are.
A virt machine's display is a picture a driver task drew from text cells with its font
(adapters/user/drivers/virtio_gpu_driver.c): the emulator's picture of the screen is read
back cell by cell with that same font. A cell that is no character of the font fails.

Both can also be asked which colour each character is in (`inks()`): the console log's
window shows the kernel's text in one and what tasks printed in another.
"""
import re

FONT = "adapters/user/drivers/font_8x16.h"
COLOURS = "adapters/user/drivers/virtio_gpu.h"  # gpu_colour(): a pixel for each of a cell's sixteen
COLUMNS, ROWS, GLYPH_WIDTH, GLYPH_HEIGHT = 80, 25, 8, 16
PC_CELLS = 0xB8000  # where a PC's adapter has its text cells, two bytes a cell


def glyphs():
    """The display driver's font, read from its header: from a glyph's sixteen rows of
    dots to the character it draws."""
    with open(FONT, encoding="ascii") as header:
        rows = re.findall(r"\{((?:0x[0-9A-F]{2},?){16})\}", header.read())
    if len(rows) != 95:
        raise RuntimeError(f"{FONT}: expected 95 glyphs, found {len(rows)}")
    return {bytes(int(byte, 16) for byte in row.split(",")): chr(32 + index)
            for index, row in enumerate(rows)}


def colours():
    """The display driver's sixteen colours, read from its header: from a pixel's red,
    green and blue to the number a cell names the colour by."""
    with open(COLOURS, encoding="utf-8") as header:
        table = re.search(r"colours\[16\] = \{([^}]*)\}", header.read())
    numbers = [int(number, 16) for number in re.findall(r"0x[0-9A-F]{6}", table.group(1))] if table else []
    if len(set(numbers)) != 16:
        raise RuntimeError(f"{COLOURS}: expected 16 colours, found {len(set(numbers))}")
    return {number.to_bytes(3, "big"): index for index, number in enumerate(numbers)}


def picture_pixels(path):
    """The emulator's picture of a drawn display (a PPM file): its width and its pixels,
    three bytes each."""
    with open(path, "rb") as picture:
        magic, size, depth, pixels = picture.read().split(b"\n", 3)
    width, height = map(int, size.split())
    if (magic, depth) != (b"P6", b"255") or (width, height) != (COLUMNS * GLYPH_WIDTH, ROWS * GLYPH_HEIGHT):
        raise RuntimeError(f"the screen is {magic} {size} {depth}, not a {COLUMNS}x{ROWS} display's picture")
    return width, pixels


def picture_rows(path):
    """The rows of text in the emulator's picture of a drawn display. A cell is read as
    light ink on dark paper, and where that is no character, as dark ink on light paper,
    which is how a row in reversed colours is drawn. A dot is light if any of its red,
    green and blue is: a character is drawn in grey, or in a colour."""
    width, pixels = picture_pixels(path)
    font = glyphs()
    rows = []
    for row in range(ROWS):
        text = ""
        for column in range(COLUMNS):
            dots = bytearray(GLYPH_HEIGHT)
            for y in range(GLYPH_HEIGHT):
                start = 3 * ((row * GLYPH_HEIGHT + y) * width + column * GLYPH_WIDTH)
                for x in range(GLYPH_WIDTH):
                    if max(pixels[start + 3 * x:start + 3 * x + 3]) > 127:
                        dots[y] |= 0x80 >> x
            reversed_dots = bytes(byte ^ 0xFF for byte in dots)
            if bytes(dots) in font:
                text += font[bytes(dots)]
            elif reversed_dots in font:
                text += font[reversed_dots]
            else:
                raise RuntimeError(f"the screen's cell at row {row}, column {column} is no character")
        rows.append(text.rstrip())
    return rows


def picture_inks(path):
    """For each cell of a drawn display, the number of the colour its character is drawn
    in on black paper: None for a cell with nothing drawn in it, and for one on paper of
    another colour. A cell drawn in two colours fails."""
    width, pixels = picture_pixels(path)
    numbers = colours()
    black = bytes(3)
    rows = []
    for row in range(ROWS):
        inks = []
        for column in range(COLUMNS):
            seen = set()
            for y in range(GLYPH_HEIGHT):
                start = 3 * ((row * GLYPH_HEIGHT + y) * width + column * GLYPH_WIDTH)
                seen.update(pixels[start + 3 * x:start + 3 * x + 3] for x in range(GLYPH_WIDTH))
            if not seen <= numbers.keys():
                raise RuntimeError(f"the screen's cell at row {row}, column {column} has a colour "
                                   "that is none of the display's sixteen")
            if len(seen) > 2:
                raise RuntimeError(f"the screen's cell at row {row}, column {column} is drawn in "
                                   f"{len(seen)} colours")
            ink = seen - {black}
            inks.append(numbers[ink.pop()] if black in seen and ink else None)
        rows.append(inks)
    return rows


def cells_inks(path):
    """The same for a PC's text cells: the low half of each cell's second byte is its
    character's colour, the high half its paper's."""
    with open(path, "rb") as memory:
        cells = memory.read()
    if len(cells) != 2 * COLUMNS * ROWS:
        raise RuntimeError(f"read {len(cells)} bytes of text cells, not {2 * COLUMNS * ROWS}")
    return [[cells[2 * at + 1] & 15 if cells[2 * at] not in (0, 0x20) and cells[2 * at + 1] >> 4 == 0 else None
             for at in range(COLUMNS * row, COLUMNS * (row + 1))] for row in range(ROWS)]


def cells_rows(path):
    """The rows of text in a PC's text cells, saved from the guest's memory: the
    character is each cell's first byte."""
    with open(path, "rb") as memory:
        cells = memory.read()
    if len(cells) != 2 * COLUMNS * ROWS:
        raise RuntimeError(f"read {len(cells)} bytes of text cells, not {2 * COLUMNS * ROWS}")
    return [cells[2 * COLUMNS * row:2 * COLUMNS * (row + 1):2].decode("latin-1").rstrip(" \0")
            for row in range(ROWS)]


def saved(ask, directory, pc):
    """Save what the display shows now and return the file: a PC's cells, or the picture.
    `ask(command, arguments)` asks the emulator's monitor (QMP); `directory` is where the
    file is kept for a moment."""
    if pc:
        path = f"{directory}/cells.bin"
        ask("human-monitor-command",
            {"command-line": f'pmemsave {PC_CELLS:#x} {2 * COLUMNS * ROWS} "{path}"'})
    else:
        path = f"{directory}/screen.ppm"
        ask("screendump", {"filename": path})
    return path


def rows(ask, directory, pc):
    """What the display shows now, as rows of text."""
    path = saved(ask, directory, pc)
    return cells_rows(path) if pc else picture_rows(path)


def rows_and_inks(ask, directory, pc):
    """What the display shows now, from one reading of it: its rows of text, and for each
    row the colour of each cell's character (picture_inks())."""
    path = saved(ask, directory, pc)
    return (cells_rows(path), cells_inks(path)) if pc else (picture_rows(path), picture_inks(path))
