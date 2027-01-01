/*
 * Test of the HAL PCG-6500 emulation (hal.c): switching it on in register bank $fc, the user
 * port protocol, the character set copy in block 1 of the video RAM, and the display of it by
 * the Viccy. The protocol is sent as the card's demo program does, and as the FPGA testbench
 * fpga/sim/hal/tb_hal.vhd does.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "mem.h"
#include "upetmem.h"
#include "graphlib.h"
#include "viccy2.h"
#include "ctrl.h"
#include "hsg.h"
#include "hal.h"

memmap_t cpumap[UPETPAGES];

static graphlib_pixel_t framebuffer[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static int shown = GRAPHLIB_HEIGHT;
static unsigned long long qclk;
static alarm_context_t ctx;
static uchar *vram;

/* what is not under test */
char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
trap_t *add_mem_trap(bank_t *b, saddr a, void (*f)(CPU *, scnt), const char *n) {
	(void)b; (void)a; (void)f; (void)n; return NULL;
}
trap_t *rm_mem_trap(bank_t *b, saddr a) { (void)b; (void)a; return NULL; }
scnt bank_mem_peek(bank_t *b, saddr a) { (void)b; (void)a; return 0; }
void bank_mem_poke(bank_t *b, saddr a, scnt v) { (void)b; (void)a; (void)v; }
void mon_register_bank(bank_t *b) { (void)b; }
void vmem_set(uchar *v, scnt mask) { (void)v; (void)mask; }
void spi_ipl(uchar *v) { (void)v; }
void cpu_set_irq(scnt mask, uchar value) { (void)mask; (void)value; }
void cpu_set_force_bank0(int flag) { (void)flag; }
void cpu_set_speed_mode(unsigned int mode) { (void)mode; }
void cpu_set_hide_bogus(int flag) { (void)flag; }
void cpu_set_clock_12m5(int flag) { (void)flag; }
int i2c_is_fitted(void) { return 0; }
int i2c_hpd(void) { return 0; }
void i2c_reset_switch(void) {}
graphlib_pixel_t *graphlib_get_framebuffer(void) { return framebuffer; }
void graphlib_update(void) {}
int graphlib_poll_events(void) { return 0; }
void graphlib_set_height(int height) { shown = height; }
int graphlib_get_height(void) { return shown; }

void io_wr(scnt a, scnt v) {
	if ((a & 0xff) < 0x10) ctrl_wr(a, v);
	else if ((a & 0xff) >= 0x80) viccy2_wr(a, v);
}
scnt io_rd(scnt a) {
	return (a & 0xff) < 0x10 ? ctrl_rd(a) : (a & 0xff) >= 0x80 ? viccy2_rd(a) : 0;
}
scnt io_peek(scnt a) {
	return (a & 0xff) < 0x10 ? ctrl_rd(a) : (a & 0xff) >= 0x80 ? viccy2_peek(a) : 0;
}

/* the clock runs a bit with each access, and in steps of 1 us for the alarms */
static unsigned long long get_qclk(void) { return qclk; }

static void run(unsigned int n) {
	while (n) {
		unsigned int step = 54 - qclk % 54;
		if (step > n) step = n;
		qclk += step;
		n -= step;
		if (qclk % 54 == 0) advance_clock(&ctx, 1);
	}
}

static void poke(int a, int v) { run(4); setbyt(a, v); }
static int peek(int a) { run(4); return getbyt(a); }

static void reg(int r, int v) { poke(0xe880 + r, v); }

static void frame(void) { run(864 * 2 * 625 * 2); }

static void bank(int b, int r, int v) {
	poke(0xe800, b); poke(0xe800 + r, v); poke(0xe800, 0xff);
}

static void setup(void) {
	alarm_context_init(&ctx, "test");
	qclk = 0;
	hsg_set_fitted(1);
	mem_init();
	mem_start();
	vram = mem_video_ram();
	viccy2_set_clock(get_qclk);
	viccy2_init(&ctx, vram, 1);
	poke(0xe800, 0xff);
	poke(0xe801, 0);
	poke(0xe807, 0x42);		/* 80 columns */
	poke(0xe880, 32); poke(0xe881, 0x54);
	reg(6, 25); reg(12, 0x90); reg(13, 0); reg(20, 0xd0); reg(21, 0);
	reg(24, 3); reg(25, 2); reg(26, 0xf0); reg(34, 2);
	reg(10, 0); reg(14, 0x90); reg(15, 0);	/* cursor */
}

/*
 * HAL PCG-6500 (hal.c): the user port protocol as the card's demo program sends
 * it, nine port A values per byte; the byte lands in the character set copy in
 * block 1 (normal and reverse), and the video controller shows block 1.
 */
static void hal_send(int x, int y, int b) {
	int h = b >> 4, l = b & 15;
	hal_pa(0xc0 | h); hal_pa(h);
	hal_pa(0x80 | l); hal_pa(l);
	hal_pa(0x40 | (x >> 2)); hal_pa(x >> 2);
	hal_pa((x & 3) << 3); hal_pa(0x20 | (x & 3) << 3 | y);
	hal_pa(0);
}

static int same_screen(const graphlib_pixel_t *a) {
	return !memcmp(a, framebuffer, GRAPHLIB_WIDTH * 576 * sizeof(*a));
}

static void test_hal(void) {
	static graphlib_pixel_t text[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
	unsigned int a = 0x2000 + 0x1000 + 0x41 * 16 + 3;
	int i;

	/* text screen with all screen codes, the lower/upper case set (VIA CA2 = 1),
	   and the copy of the character set in block 1 */
	for (i = 0; i < 0x2000; i++) vram[i] = vram[0x2000 + i] = i * 37 + i / 256 * 11 + 1;
	for (i = 0; i < 0x800; i++) { vram[0x9000 + i] = i; vram[0xd000 + i] = 5; }
	viccy2_set_charset(1);
	frame(); frame();
	memcpy(text, framebuffer, sizeof(text));

	/* off: nothing is written */
	hal_send(1, 3, 0xa5);
	assert(vram[a] != 0xa5 && !hal_is_enabled());

	/* on: $e801 bit 1 in bank $fc, readable; the copy looks the same */
	bank(0xfc, 1, 0x02);
	poke(0xe800, 0xfc);
	assert(peek(0xe801) == 2 && hal_is_enabled() && !hsg_is_enabled());
	poke(0xe800, 0xff);
	frame(); frame();
	assert(same_screen(text));

	/* code $41 line 3, and its reverse character $c1 */
	hal_send(1, 3, 0xa5);
	assert(vram[a] == 0xa5 && vram[a + 0x800] == 0x5a);
	assert(vram[a - 0x2000] != 0xa5);	/* block 0 is not changed */
	/* the last code, line 7: the high nibble stays latched if only the low one is sent */
	hal_send(63, 7, 0x3c);
	assert(vram[0x3000 + 0x7f * 16 + 7] == 0x3c && vram[0x3000 + 0xff * 16 + 7] == 0xc3);
	frame(); frame();
	assert(!same_screen(text));

	/* off again: block 0 is shown */
	bank(0xfc, 1, 0);
	frame(); frame();
	assert(same_screen(text));

	/* no drawing engine, no register bank $fc: cannot be switched on */
	hsg_set_fitted(0);
	hal_set_enable(2);
	assert(!hal_is_enabled());
	hsg_set_fitted(1);
	viccy2_set_charset(0);
}

int main(void) {
	setup();
	test_hal();
	puts("HAL tests passed");
	return 0;
}
