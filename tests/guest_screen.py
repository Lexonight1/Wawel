"""What a guest's display of text shows, read back from the emulator as rows of text.

A PC's display is its adapter's text cells, which are memory: they are read as they are.
A virt machine's display is a picture a driver task drew from text cells with its font
(adapters/user/drivers/virtio_gpu_driver.c): the emulator's picture of the screen is read
back cell by cell with that same font. A cell that is no character of the font fails.
"""
import re

FONT = "adapters/user/drivers/font_8x16.h"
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


def picture_rows(path):
    """The rows of text in the emulator's picture of a drawn display (a PPM file). A
    cell is read as light ink on dark paper, and where that is no character, as dark ink
    on light paper, which is how a row in reversed colours is drawn."""
    with open(path, "rb") as picture:
        magic, size, depth, pixels = picture.read().split(b"\n", 3)
    width, height = map(int, size.split())
    if (magic, depth) != (b"P6", b"255") or (width, height) != (COLUMNS * GLYPH_WIDTH, ROWS * GLYPH_HEIGHT):
        raise RuntimeError(f"the screen is {magic} {size} {depth}, not a {COLUMNS}x{ROWS} display's picture")
    font = glyphs()
    rows = []
    for row in range(ROWS):
        text = ""
        for column in range(COLUMNS):
            dots = bytearray(GLYPH_HEIGHT)
            for y in range(GLYPH_HEIGHT):
                start = 3 * ((row * GLYPH_HEIGHT + y) * width + column * GLYPH_WIDTH)
                for x in range(GLYPH_WIDTH):
                    if pixels[start + 3 * x] > 127:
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


def cells_rows(path):
    """The rows of text in a PC's text cells, saved from the guest's memory: the
    character is each cell's first byte."""
    with open(path, "rb") as memory:
        cells = memory.read()
    if len(cells) != 2 * COLUMNS * ROWS:
        raise RuntimeError(f"read {len(cells)} bytes of text cells, not {2 * COLUMNS * ROWS}")
    return [cells[2 * COLUMNS * row:2 * COLUMNS * (row + 1):2].decode("latin-1").rstrip(" \0")
            for row in range(ROWS)]


def rows(ask, directory, pc):
    """What the display shows now. `ask(command, arguments)` asks the emulator's monitor
    (QMP); `directory` is where the picture or the cells are saved for a moment."""
    if pc:
        path = f"{directory}/cells.bin"
        ask("human-monitor-command",
            {"command-line": f'pmemsave {PC_CELLS:#x} {2 * COLUMNS * ROWS} "{path}"'})
        return cells_rows(path)
    path = f"{directory}/screen.ppm"
    ask("screendump", {"filename": path})
    return picture_rows(path)
