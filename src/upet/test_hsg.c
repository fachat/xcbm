/*
 * Test of the drawing engine (ef936x.c), its registers in the Viccy, and the HSG card, together
 * with the memory mapping and the register banks.
 *
 * The checks of the card are those of fpga/sim/ef936x/tb_hsg.vhd. The dotted line is the
 * example of the EF9365 datasheet, page 17.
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
#include "ef936x.h"
#include "hsg.h"

memmap_t cpumap[UPETPAGES];

static graphlib_pixel_t framebuffer[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static int shown = GRAPHLIB_HEIGHT;
static int irq;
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
void cpu_set_irq(scnt mask, uchar value) { (void)mask; irq = value; }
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

/* registers: Viccy, engine in the Viccy, and card */
static void reg(int r, int v) { poke(0xe880 + r, v); }
static int rdreg(int r) { return peek(0xe880 + r); }
static void h(int r, int v) { poke(0xaf00 + r, v); }
static int rdh(int r) { return peek(0xaf00 + r); }

static void cmd(int c) {
	h(0x70, c);
	assert(!(rdh(0x70) & 4));	/* busy at once */
	while (!(rdh(0x70) & 4)) ;
}

static void pos(int x, int y) {
	h(0x78, x >> 8); h(0x79, x & 255); h(0x7a, y >> 8); h(0x7b, y & 255);
}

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

/* not fitted: as in an FPGA without the engine */
static void test_not_fitted(void) {
	hsg_set_fitted(0);
	reg(63, 4); reg(63, 255);
	assert(rdreg(63) == 4);
	reg(63, 0);
	reg(35, 0xff);
	assert(rdreg(35) == 0x0f);
	reg(35, 0);
	poke(0xe800, 0xfc);
	assert(peek(0xe800) == 0xff);
	poke(0xe800, 0x00);
	assert(peek(0xe805) == 0);
	poke(0xe800, 0xff);
	hsg_set_fitted(1);
	poke(0xe800, 0x00);
	assert(peek(0xe801) == 0xe2 && peek(0xe805) == 1);
	poke(0xe800, 0xff);
}

static void g(int r, int v) { reg(64 + r, v); }
static int rdg(int r) { return rdreg(64 + r); }
static void gcmd(int c) { g(0, c); while (!(rdg(0) & 4)) ; }

static int pixel(int x, int y) {
	return (vram[(511 - y) * 64 + x / 8] >> (7 - x % 8)) & 1;
}

static void test_engine(void) {
	static const int example[18] =
		{ 75,76,77,77,78,79,80,80,81,82,83,83,84,85,86,86,87,88 };
	static const char *letter[8] =		/* page 21 */
		{ "01110", "10001", "10001", "11111", "10001", "10001", "10001", "00000" };
	int i, x, y;

	/* unused windows cannot be selected */
	reg(63, 5);
	assert(rdreg(63) == 0);
	reg(63, 255);
	assert(rdreg(63) == 255);
	/* reset values */
	assert((rdg(0) & 5) == 5 && rdg(1) == 0 && rdg(3) == 0x11 && rdg(4) == 0xff);
	assert(rdg(19) == 1 && rdg(22) == 64 && rdg(26) == 0);
	/* unused bits */
	for (i = 1; i < 25; i++) g(i, 0xff);
	assert(rdg(1) == 0x7f && rdg(2) == 0x0f && rdg(8) == 0x0f && rdg(9) == 0xff);
	assert(rdg(12) == 0 && rdg(18) == 3 && rdg(19) == 15 && rdg(21) == 0x13 && rdg(24) == 3);
	assert(rdg(0) & 8);		/* outside */
	g(16, 0); g(17, 0); g(18, 0); g(19, 1); g(20, 0); g(21, 0); g(22, 64); g(23, 0); g(24, 0);

	gcmd(7);
	assert(rdg(1) == 0 && rdg(3) == 0x11 && rdg(9) == 0 && !(rdg(0) & 8));
	for (i = 0; i < 0x8000; i++) assert(vram[i] == 0);
	/* the example of the datasheet */
	g(1, 3); g(2, 1); g(5, 17); g(7, 13); g(9, 47); g(11, 75);
	gcmd(0x13);
	assert(rdg(9) == 30 && rdg(11) == 88);
	for (i = 0; i < 18; i++)
		for (y = 70; y < 95; y++)
			assert(pixel(47 - i, y) == (y == example[i] && !(i / 2 % 2)));
	g(1, 3); g(2, 0); g(9, 100); g(11, 100);
	gcmd('A');
	assert(rdg(9) == 106);
	for (y = 0; y < 8; y++)
		for (x = 0; x < 5; x++)
			assert(pixel(100 + x, 107 - y) == letter[y][x] - '0');
	/* the engine ignores commands while it is busy */
	gcmd(6);
	g(1, 3); g(5, 255);
	g(0, 0x10); g(0, 0x05);
	while (!(rdg(0) & 4)) ;
	assert(rdg(9) == 255);
	/* time: 256 dots take 38 us, clear screen 2.4 ms */
	{
		unsigned long long t = qclk;
		gcmd(0x10);
		assert(qclk - t > 37 * 54 && qclk - t < 40 * 54);
		t = qclk;
		gcmd(4);
		assert(qclk - t > 2400 * 54 && qclk - t < 2460 * 54);
	}
	/* no writes to banks that do not exist */
	g(17, 8);
	memset(mem_ext_ram(1), 0x55, 100);
	gcmd(12);
	assert(mem_ext_ram(1)[0] == 0x55);
	ef936x_set_ext_ram(mem_ext_ram(1));
	gcmd(12);
	assert(mem_ext_ram(1)[0] == 0xff && vram[0] == 0);
	ef936x_set_ext_ram(NULL);
	g(17, 0);
}

static void test_interrupts(void) {
	int st, n;

	/* ready */
	reg(35, 0x10);
	g(1, 0x43); g(5, 200);
	g(0, 0x10);
	assert(!irq && !(rdreg(36) & 0x90));
	run(54 * 100);
	assert(irq && (rdreg(36) & 0x90) == 0x90);
	/* the monitor does not change it */
	assert((viccy2_peek(0xe8c0) & 0xf0) == 0xc0);
	assert((rdg(0) & 0xf0) == 0xc0 && !irq && !(rdg(0) & 0xf0));
	/* with the index register, and cleared by r36 */
	g(0, 5);	/* polling STATUS would clear it */
	run(54);
	poke(0xe880, 64);
	assert(irq);
	poke(0xe884 + 32, 0x10);
	assert(!irq && !(peek(0xe881) & 0x40));
	/* masked in the Viccy */
	g(0, 5);
	run(54);
	assert(irq);
	reg(35, 0);
	assert(!irq && (rdreg(36) & 0x90) == 0x10);
	rdg(0);
	/* vertical blanking: once per frame */
	g(1, 0x20);
	frame();
	rdg(0);
	for (n = st = 0; st < 864 * 625 * 2 / 540 * 10; st++) {
		run(540 - 4);
		n += (rdg(0) & 0x20) != 0;
	}
	assert(n == 10);
	/* light pen: ends with the next frame, i.e. 12.8 + 20 ms after the start of this one */
	g(1, 0x10);
	while (!(rdg(0) & 2)) run(54);
	while (rdg(0) & 2) run(54);
	gcmd(8);
	for (n = 0; !((st = rdg(0)) & 1); n++) run(54);
	assert((st & 0x92) == 0x92 && n > 25000 && n < 35000);
	g(1, 0);
	reg(63, 0);
}

/* regression test for all dots: the same sequence was compared with EF936x.vhd in GHDL */
static unsigned int seed = 1;
static int rnd(int n) {
	seed = seed * 1103515245u + 12345u;
	return (seed >> 16) % n;
}
static unsigned int crc(const uchar *p, int n) {
	unsigned int c = ~0u;
	int i;
	while (n--) {
		c ^= *p++;
		for (i = 0; i < 8; i++) c = (c >> 1) ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}

#ifndef CRC_RANDOM
#define	CRC_RANDOM	0xa9973cb2
#endif

static void test_random(void) {
	unsigned int c;
	int i;

	memset(vram, 0, 0x80000);
	for (i = 0; i < 2000; i++) {
		if (i % 4 == 0) {
			ef936x_wr(16, rnd(256)); ef936x_wr(17, rnd(9)); ef936x_wr(18, rnd(4));
			ef936x_wr(19, rnd(16)); ef936x_wr(20, rnd(16)); ef936x_wr(21, rnd(32));
			ef936x_wr(22, rnd(100)); ef936x_wr(23, rnd(256)); ef936x_wr(24, rnd(2));
		}
		ef936x_wr(1, rnd(16) | 1); ef936x_wr(2, rnd(16)); ef936x_wr(3, rnd(256) & 0x33);
		ef936x_wr(5, rnd(256)); ef936x_wr(7, rnd(256));
		ef936x_wr(8, rnd(8) ? rnd(2) : rnd(16)); ef936x_wr(9, rnd(256));
		ef936x_wr(10, rnd(8) ? rnd(2) : rnd(16)); ef936x_wr(11, rnd(256));
		ef936x_wr(0, i % 50 ? 10 + rnd(246) : 12);
		qclk += 2000000;
	}
	c = crc(vram, 0x80000);
	if (getenv("HSG_CRC")) printf("crc %08x\n", c);
	else assert(c == CRC_RANDOM);
}

/* the frame must show the bitmap, centered, and the border around it */
static void check_bitmap(int address, int height, int hz60) {
	int lines = hz60 ? 480 : 576, y0 = hz60 ? -15 : 32, x0 = 103;
	int x, y, set = 0;

	assert(shown == lines);
	for (y = 0; y < lines; y++) {
		for (x = 0; x < GRAPHLIB_WIDTH; x++) {
			int px = x - x0, py = y - y0, want = 0x02;	/* border: colour 2 */
			if (px >= 0 && px < 512 && py >= 0 && py < 512) {
				if (height == 256) py /= 2;
				want = vram[address + py * 64 + px / 8] >> (7 - px % 8) & 1;
				set += want;
				want = want ? 0xff : 0x00;
			}
			assert(framebuffer[y * GRAPHLIB_WIDTH + x] == want);
		}
	}
	assert(set > 1000);
}

static void picture(int height, const char *text) {
	int i;
	cmd(7); cmd(0); cmd(2);
	h(0x75, 255); h(0x77, 255);
	pos(0, 0); cmd(0x11); cmd(0x11);
	pos(511, 0); cmd(0x13); cmd(0x13);
	pos(0, 0); for (i = 0; i < 3; i++) cmd(0x10);
	pos(0, height - 1); for (i = 0; i < 3; i++) cmd(0x10);
	h(0x73, 0x44);
	pos(40, height - 60);
	while (*text) cmd(*text++);
}

static void test_card(void) {
	static graphlib_pixel_t text[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
	int i, line;

	/* RAM at $afxx without the card. Register bank $fc */
	poke(0xaf00, 0x12); poke(0xaf70, 0x34); poke(0xaf30, 0x56); poke(0xaf78, 0x78);
	poke(0xae70, 0x9a); poke(0xb070, 0xbc); poke(0x2af78, 0xde);
	assert(peek(0xaf00) == 0x12 && peek(0xaf78) == 0x78);
	poke(0xe800, 0xfc);
	assert(peek(0xe800) == 0xfc && peek(0xe801) == 0 && peek(0xe80f) == 0);
	poke(0xe800, 0xff);

	/* text screen */
	for (i = 0; i < 0x2000; i++) vram[i] = i * 37 + i / 256 * 11 + 1;
	for (i = 0; i < 0x800; i++) { vram[0x9000 + i] = i; vram[0xd000 + i] = 5; }
	frame(); frame();
	memcpy(text, framebuffer, sizeof(text));

	reg(63, 255);
	g(16, 0); g(17, 1); g(18, 0); g(19, 1); g(20, 0); g(21, 0); g(22, 64);
	bank(0xfc, 1, 0xff);
	poke(0xe800, 0xfc);
	assert(peek(0xe801) == 1);
	poke(0xe800, 0xff);
	assert(peek(0xe801) == 0);

	for (i = 0; i < 2; i++) {
		int height = i ? 256 : 512;
		int row = 0x10000 + (height - 1 - 100) * 64;

		g(21, i);
		h(0, 0);
		pos(0x123, 0x145);
		assert(rdh(0x78) == 1 && rdh(0x79) == 0x23 && rdh(0x7a) == 1 && rdh(0x7b) == 0x45);
		assert(rdg(9) == 0x23);
		assert(rdh(0x10) == 0 && rdh(0) == 0 && rdh(0x74) == 0xff && rdh(0x80) == 0);
		if (!i) {
			picture(512, "HSG 512x512");
			h(0, 0x1a);		/* the page bits have no function */
			frame(); frame();
			check_bitmap(0x10000, 512, 0);
			reg(8, 0x40);
			frame(); frame();
			check_bitmap(0x10000, 512, 1);
			reg(8, 0);
			frame();
		} else {
			picture(256, "PAGE 1");
			h(0, 2);
			picture(256, "PAGE 2");
			assert(memcmp(vram + 0x10000, vram + 0x14000, 0x4000));
			h(0, 0x08); frame(); frame();
			check_bitmap(0x10000, 256, 0);
			h(0, 0x18); frame(); frame();
			check_bitmap(0x14000, 256, 0);
			h(0, 0);
		}
		/* XOR, and pixel read */
		cmd(4); cmd(0); cmd(2);
		h(0x75, 4); pos(8, 100); cmd(0x10);
		assert(vram[row + 1] == 0xf8);
		h(0, 4); pos(10, 100); cmd(0x10); h(0, 0);
		assert(vram[row + 1] == 0xc6);
		pos(8, 100); cmd(15);
		assert(rdh(0x20) == 0x9c && rdh(0x30) == 0x9c);
		pos(16, 100); cmd(15);
		assert(rdh(0x20) == 0xff);
		if (i) {
			h(0, 2); pos(8, 100); cmd(15);
			assert(rdh(0x20) == 0xff);
			h(0, 0);
		}
	}
	/* the display switch does not change the registers */
	h(0, 8);
	frame();
	assert(rdreg(32) == 0x54 && rdreg(6) == 25 && rdreg(24) == 3);

	/* a write to $e801 also switches the display back */
	bank(0xfc, 1, 0);
	frame(); frame();
	for (line = 0; line < 576; line++)
		assert(!memcmp(text + line * GRAPHLIB_WIDTH, framebuffer + line * GRAPHLIB_WIDTH,
			GRAPHLIB_WIDTH * sizeof(*text)));

	/* the memory behind and beside the registers has not changed */
	assert(peek(0xaf00) == 0x12 && peek(0xaf70) == 0x34 && peek(0xaf30) == 0x56 && peek(0xaf78) == 0x78);
	assert(peek(0xae70) == 0x9a && peek(0xb070) == 0xbc);
	bank(0xfc, 1, 1);
	assert(peek(0x2af78) == 0xde && peek(0xae70) == 0x9a);
	/* also with write protection, and with something else mapped to $a000 */
	poke(0xe801, 0x20);
	h(0x79, 0x5a);
	poke(0xae70, 0);
	assert(rdh(0x79) == 0x5a && peek(0xae70) == 0x9a);
	poke(0xe801, 0);
	poke(0xe80b, 0x12);
	poke(0xae70, 0x77);
	assert(rdh(0x79) == 0x5a && vram[0x12e70] == 0x77);
	poke(0xe80b, 1);
	assert(peek(0xae70) == 0x9a);
	/* removed */
	hsg_set_fitted(0);
	assert(peek(0xaf78) == 0x78);
	hsg_set_fitted(1);
}

int main(void) {
	setup();
	test_not_fitted();
	test_engine();
	test_interrupts();
	test_random();
	memset(vram, 0, 0x80000);
	setup();
	test_card();
	puts("HSG tests passed");
	return 0;
}
