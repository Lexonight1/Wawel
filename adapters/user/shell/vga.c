#include "shell.h"

/* The display's text cells (text_cells.h): a PC's VGA memory, or a frame that a display
 * driver task draws from each time display_bell rings. */
volatile uint16_t *vga_buf = (volatile uint16_t *)0;
cap_id_t display_bell = EXO_INVALID_CAP;
static int vga_row = 0;
static int vga_col = 0;

/* The cells changed: a display that is drawn by a driver task shows it once told. */
static void display_changed(void) {
    if (vga_buf && display_bell != EXO_INVALID_CAP) sys_mailbox_ring(display_bell);
}

void vga_clear(void) {
    if (!vga_buf) return;
    for (int i = 0; i < 80 * 25; i++) {
        vga_buf[i] = (uint16_t)(' ' | (0x0F << 8));
    }
    vga_row = 0;
    vga_col = 0;
    display_changed();
}

static void vga_putc(char c) {
    if (!vga_buf) return;
    if (c == '\n') {
        vga_col = 0;
        vga_row++;
    } else if (c == '\b') {
        if (vga_col > 0) {
            vga_col--;
        } else if (vga_row > 0) {
            vga_row--;
            vga_col = 79;
        }
        vga_buf[vga_row * 80 + vga_col] = (uint16_t)(' ' | (0x0F << 8));
    } else {
        vga_buf[vga_row * 80 + vga_col] = (uint16_t)((uint8_t)c | (0x0F << 8));
        vga_col++;
        if (vga_col >= 80) {
            vga_col = 0;
            vga_row++;
        }
    }
    if (vga_row >= 25) {
        for (int r = 1; r < 25; r++) {
            for (int col = 0; col < 80; col++) {
                vga_buf[(r - 1) * 80 + col] = vga_buf[r * 80 + col];
            }
        }
        for (int col = 0; col < 80; col++) {
            vga_buf[24 * 80 + col] = (uint16_t)(' ' | (0x0F << 8));
        }
        vga_row = 24;
    }
}

void shell_puts(const char *s) {
    size_t len = exo_strlen(s);
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = len - offset;
        if (chunk > 512) chunk = 512;
        if (sys_write(1, s + offset, chunk) < 0) break;
        offset += chunk;
    }
    while (*s) {
        vga_putc(*s++);
    }
    display_changed();
}

void shell_print_uint(uint64_t val) {
    char buf[24];
    exo_format_uint(val, buf);
    shell_puts(buf);
}

void shell_print_hex(uint64_t val) {
    char buf[19];
    exo_format_hex(val, buf);
    shell_puts(buf);
}

cap_id_t shell_scratch_map(uint64_t vaddr, uint16_t rights) {
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (frame == EXO_INVALID_CAP) {
        return EXO_INVALID_CAP;
    }
    if (sys_cap_bind(frame, vaddr, rights) != 0) {
        sys_cap_revoke(frame);
        return EXO_INVALID_CAP;
    }
    return frame;
}

void shell_scratch_unmap(cap_id_t cap) {
    if (cap != EXO_INVALID_CAP) {
        sys_cap_revoke(cap);
    }
}
