#include <assert.h>
#include <stdio.h>
#include "uart16550.h"

static int irq, ready = 1, count;
static unsigned char output[32];
static void set_irq(void *opaque, int asserted) { (void)opaque; irq = asserted; }
static int transmit(void *opaque, unsigned char c) {
	(void)opaque;
	if (!ready) return 0;
	output[count++] = c;
	return 1;
}

static void test_word_lengths(void) {
	uart16550_t u;
	CLOCK now = 0;
	int width;

	uart16550_init(&u, set_irq, transmit, NULL);
	ready = 1;
	count = 0;
	for (width = 5; width <= 8; width++) {
		unsigned char expected = (1u << width) - 1;
		uart16550_write(&u, 3, width - 5, now);
		uart16550_receive(&u, 0xff, now);
		assert(uart16550_read(&u, 0, now) == expected);

		uart16550_write(&u, 0, 0xff, now);
		now += uart16550_character_time(&u);
		uart16550_service(&u, now);
		assert(count == width - 4 && output[count - 1] == expected);

		uart16550_write(&u, 4, 0x10, now);
		uart16550_write(&u, 0, 0xff, now);
		now += uart16550_character_time(&u);
		uart16550_service(&u, now);
		assert(uart16550_read(&u, 0, now) == expected);
		assert(count == width - 4);
		uart16550_write(&u, 4, 0, now);
	}
}

int main(void) {
	uart16550_t u;
	CLOCK t;
	int i;
	uart16550_init(&u, set_irq, transmit, NULL);
	assert(uart16550_read(&u, 5, 0) == 0x60);
	uart16550_write(&u, 3, 0x83, 0);
	uart16550_write(&u, 0, 12, 0);
	uart16550_write(&u, 1, 0, 0);
	assert(uart16550_read(&u, 0, 0) == 12);
	uart16550_write(&u, 3, 3, 0);
	t = uart16550_character_time(&u);
	assert(t == 1042);
	uart16550_write(&u, 1, 2, 0);
	assert(irq && uart16550_peek(&u, 2, 0) == 2);
	assert(uart16550_read(&u, 2, 0) == 2 && !irq);
	uart16550_write(&u, 0, 'A', 0);
	assert(irq && (uart16550_peek(&u, 5, 0) & 0x60) == 0x20);
	ready = 0;
	uart16550_service(&u, t);
	assert(!count && !(uart16550_peek(&u, 5, t) & 0x40));
	ready = 1;
	uart16550_service(&u, t + 1);
	assert(count == 1 && output[0] == 'A');
	assert(uart16550_peek(&u, 5, t + 1) & 0x40);

	uart16550_write(&u, 1, 5, 2000);
	uart16550_write(&u, 2, 0x41, 2000);
	for (i = 0; i < 3; i++) uart16550_receive(&u, i, 2000);
	assert(!irq);
	assert((uart16550_peek(&u, 2, 2000 + 4*t) & 15) == 12);
	uart16550_service(&u, 2000 + 4*t);
	assert(irq && (uart16550_read(&u, 2, 2000 + 4*t) & 15) == 12);
	assert(uart16550_peek(&u, 0, 2000 + 4*t) == 0);
	assert(uart16550_read(&u, 0, 2000 + 4*t) == 0 && !irq);
	for (i = 3; i < 18; i++) uart16550_receive(&u, i, 7000);
	assert(u.rx_count == 16 && u.overrun);
	assert((uart16550_read(&u, 2, 7000) & 15) == 6);
	assert(uart16550_peek(&u, 5, 7000) & 2);
	assert(uart16550_read(&u, 5, 7000) & 2);
	assert(!(uart16550_peek(&u, 5, 7000) & 2));
	assert((uart16550_read(&u, 2, 7000) & 15) == 4);
	uart16550_write(&u, 2, 3, 7000);
	assert(!(uart16550_peek(&u, 5, 7000) & 1));

	uart16550_write(&u, 4, 0x1b, 8000);
	assert((uart16550_read(&u, 6, 8000) & 0xf0) == 0xb0);
	uart16550_write(&u, 0, 'Z', 8000);
	uart16550_service(&u, 8000 + t);
	assert(uart16550_read(&u, 0, 8000 + t) == 'Z' && count == 1);
	uart16550_write(&u, 4, 0x14, 10000);
	assert(uart16550_read(&u, 6, 10000) & 0x40);
	uart16550_write(&u, 4, 0x10, 10000);
	assert(uart16550_read(&u, 6, 10000) & 4);
	assert(!(uart16550_read(&u, 6, 10000) & 4));
	test_word_lengths();
	puts("UART16550 tests passed");
	return 0;
}
