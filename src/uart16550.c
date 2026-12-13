#include <string.h>

#include "uart16550.h"

static unsigned int capacity(const uart16550_t *u) {
	return (u->fcr & 1) ? 16 : 1;
}

static unsigned char word_mask(const uart16550_t *u) {
	return (1u << (5 + (u->lcr & 3))) - 1;
}

CLOCK uart16550_character_time(const uart16550_t *u) {
	unsigned int divisor = u->dll | (u->dlm << 8);
	unsigned int bits2 = 2 * (1 + 5 + (u->lcr & 3) + !!(u->lcr & 8));
	/* 5-bit words have 1.5 stop bits when LCR bit 2 is set. */
	bits2 += (u->lcr & 4) ? ((u->lcr & 3) ? 4 : 3) : 2;
	if (!divisor) divisor = 1;
	/* 1.8432 MHz UART clock, expressed in 1 MHz peripheral cycles. */
	return ((CLOCK)divisor * 16 * bits2 * 1000000 + 3686399) / 3686400;
}

static unsigned char interrupt_id(const uart16550_t *u, CLOCK now) {
	static const unsigned char trigger[] = { 1, 4, 8, 14 };
	if ((u->ier & 4) && u->overrun) return 0x06;
	if ((u->ier & 1) && u->rx_count >= ((u->fcr & 1) ? trigger[u->fcr >> 6] : 1))
		return 0x04;
	if ((u->ier & 1) && (u->fcr & 1) && u->rx_count &&
	    now - u->rx_activity >= 4 * uart16550_character_time(u))
		return 0x0c;
	if ((u->ier & 2) && u->thre_irq) return 0x02;
	if ((u->ier & 8) && u->msr_delta) return 0x00;
	return 0x01;
}

static void update_irq(uart16550_t *u, CLOCK now) {
	if (u->irq) u->irq(u->opaque, !(interrupt_id(u, now) & 1));
}

static void start_shift(uart16550_t *u, CLOCK now) {
	if (!u->shift_busy && u->tx_count) {
		u->shift = u->tx[u->tx_head] & word_mask(u);
		u->tx_head = (u->tx_head + 1) & 15;
		u->tx_count--;
		u->shift_busy = 1;
		u->tx_due = now + uart16550_character_time(u);
		if (!u->tx_count) u->thre_irq = 1;
	}
}

void uart16550_init(uart16550_t *u, void (*irq)(void *, int),
	int (*transmit)(void *, unsigned char), void *opaque) {
	memset(u, 0, sizeof(*u));
	u->irq = irq;
	u->transmit = transmit;
	u->opaque = opaque;
	u->thre_irq = 1;
	u->msr = 0xb0;
}

unsigned char uart16550_peek(const uart16550_t *u, unsigned int reg, CLOCK now) {
	switch (reg & 7) {
	case 0: return (u->lcr & 0x80) ? u->dll : (u->rx_count ? u->rx[u->rx_head] : 0);
	case 1: return (u->lcr & 0x80) ? u->dlm : u->ier;
	case 2: return ((u->fcr & 1) ? 0xc0 : 0) | interrupt_id(u, now);
	case 3: return u->lcr;
	case 4: return u->mcr;
	case 5: return (u->rx_count ? 1 : 0) | (u->overrun ? 2 : 0) |
		(!u->tx_count ? 0x20 : 0) | (!u->tx_count && !u->shift_busy ? 0x40 : 0);
	case 6: return u->msr | u->msr_delta;
	default: return u->scr;
	}
}

unsigned char uart16550_read(uart16550_t *u, unsigned int reg, CLOCK now) {
	unsigned char value = uart16550_peek(u, reg, now);
	switch (reg & 7) {
	case 0:
		if (!(u->lcr & 0x80) && u->rx_count) {
			u->rx_head = (u->rx_head + 1) & 15;
			u->rx_count--;
			u->rx_activity = now;
		}
		break;
	case 2:
		if ((value & 0x0f) == 2) u->thre_irq = 0;
		break;
	case 5: u->overrun = 0; break;
	case 6: u->msr_delta = 0; break;
	}
	update_irq(u, now);
	return value;
}

void uart16550_receive(uart16550_t *u, unsigned char value, CLOCK now) {
	if (u->rx_count == capacity(u)) {
		u->overrun = 1;
	} else {
		u->rx[(u->rx_head + u->rx_count) & 15] = value & word_mask(u);
		u->rx_count++;
		u->rx_activity = now;
	}
	update_irq(u, now);
}

void uart16550_service(uart16550_t *u, CLOCK now) {
	if (u->shift_busy && now >= u->tx_due) {
		int sent = 1;
		if (u->mcr & 0x10) uart16550_receive(u, u->shift, now);
		else if (u->transmit) sent = u->transmit(u->opaque, u->shift);
		if (sent) {
			u->shift_busy = 0;
			start_shift(u, now);
		}
	}
	update_irq(u, now);
}

void uart16550_write(uart16550_t *u, unsigned int reg, unsigned char value, CLOCK now) {
	switch (reg & 7) {
	case 0:
		if (u->lcr & 0x80) u->dll = value;
		else {
			u->thre_irq = 0;
			if (u->tx_count < capacity(u)) {
				u->tx[(u->tx_head + u->tx_count) & 15] = value;
				u->tx_count++;
				start_shift(u, now);
			}
		}
		break;
	case 1:
		if (u->lcr & 0x80) u->dlm = value;
		else {
			if (!(u->ier & 2) && (value & 2) && !u->tx_count) u->thre_irq = 1;
			u->ier = value & 15;
		}
		break;
	case 2:
		if ((u->fcr ^ value) & 1) {
			u->rx_count = u->tx_count = 0;
			u->rx_head = u->tx_head = 0;
			u->thre_irq = 1;
		}
		u->fcr = value & 0xc1;
		if (value & 2) u->rx_count = u->rx_head = 0;
		if (value & 4) {
			u->tx_count = u->tx_head = 0;
			u->thre_irq = 1;
		}
		break;
	case 3: u->lcr = value; break;
	case 4: {
		unsigned char old = u->msr;
		u->mcr = value & 0x1f;
		u->msr = (value & 0x10) ?
			((value & 2) ? 0x10 : 0) | ((value & 1) ? 0x20 : 0) |
			((value & 4) ? 0x40 : 0) | ((value & 8) ? 0x80 : 0) : 0xb0;
		u->msr_delta |= ((old ^ u->msr) >> 4) & 0x0b;
		if ((old & 0x40) && !(u->msr & 0x40)) u->msr_delta |= 4;
		break;
	}
	case 7: u->scr = value; break;
	}
	update_irq(u, now);
}
