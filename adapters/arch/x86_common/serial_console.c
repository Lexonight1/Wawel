#include "console.h"
#include "port_io.h"

/* The first PC serial port, a 16550 UART at I/O port 0x3F8. */
#define COM1_PORT 0x3F8
#define UART_DATA 0          /* with the divisor latch open: divisor low byte */
#define UART_INT_ENABLE 1    /* with the divisor latch open: divisor high byte */
#define UART_FIFO_CONTROL 2
#define UART_LINE_CONTROL 3
#define UART_LINE_STATUS 5
#define UART_TX_EMPTY 0x20

/* 38400 baud (divisor 3), 8 data bits, no parity, one stop bit, FIFOs on, no interrupts. */
void arch_console_init(void) {
    outb(COM1_PORT + UART_INT_ENABLE, 0x00);
    outb(COM1_PORT + UART_LINE_CONTROL, 0x80);
    outb(COM1_PORT + UART_DATA, 0x03);
    outb(COM1_PORT + UART_INT_ENABLE, 0x00);
    outb(COM1_PORT + UART_LINE_CONTROL, 0x03);
    outb(COM1_PORT + UART_FIFO_CONTROL, 0xC7);
}

void arch_console_putc(char c) {
    while ((inb(COM1_PORT + UART_LINE_STATUS) & UART_TX_EMPTY) == 0) {}
    outb(COM1_PORT, (uint8_t)c);
}
