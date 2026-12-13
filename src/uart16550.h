#ifndef UART16550_H
#define UART16550_H

#include "types.h"

typedef struct uart16550 {
	unsigned char dll, dlm, ier, lcr, mcr, scr, fcr;
	unsigned char rx[16], tx[16], rx_head, rx_count, tx_head, tx_count;
	unsigned char shift, shift_busy, overrun, thre_irq, msr, msr_delta;
	CLOCK tx_due, rx_activity;
	void (*irq)(void *opaque, int asserted);
	int (*transmit)(void *opaque, unsigned char value);
	void *opaque;
} uart16550_t;

void uart16550_init(uart16550_t *uart, void (*irq)(void *, int),
	int (*transmit)(void *, unsigned char), void *opaque);
unsigned char uart16550_read(uart16550_t *uart, unsigned int reg, CLOCK now);
unsigned char uart16550_peek(const uart16550_t *uart, unsigned int reg, CLOCK now);
void uart16550_write(uart16550_t *uart, unsigned int reg, unsigned char value, CLOCK now);
void uart16550_receive(uart16550_t *uart, unsigned char value, CLOCK now);
void uart16550_service(uart16550_t *uart, CLOCK now);
CLOCK uart16550_character_time(const uart16550_t *uart);

#endif
