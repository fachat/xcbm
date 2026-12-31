#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "graphlib.h"
#include "viccy2.h"

static uchar memory[65536];
static int irq, updates;
#ifdef VICCY2_USE_SDL
static graphlib_pixel_t *pixels;
#else
static graphlib_pixel_t framebuffer[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static graphlib_pixel_t *pixels = framebuffer;
#endif

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
void cpu_set_irq(scnt mask, uchar value) { (void)mask; irq = value; }
void mem_set_hsg(int flag) { (void)flag; }
#ifndef VICCY2_USE_SDL
graphlib_pixel_t *graphlib_get_framebuffer(void) { return pixels; }
void graphlib_update(void) { updates++; }
int graphlib_poll_events(void) { return 0; }
static int shown = GRAPHLIB_HEIGHT;
void graphlib_set_height(int height) { shown = height; }
int graphlib_get_height(void) { return shown; }
#endif

static void put(int reg, int value) {
	viccy2_wr(0, reg);
	viccy2_wr(1, value);
}

/* r38=5, r39=25 put the display origin at x=7, y=8 (rasterline 26) */
#define ORIGIN_X 7
#define ORIGIN_Y 8
#define ORIGIN_LINE 26
#define PIXEL(x, y) pixels[(y) * GRAPHLIB_WIDTH + (x)]
#define AT(i) pixels[ORIGIN_Y * GRAPHLIB_WIDTH + ORIGIN_X + (i)]

static int get(int reg) {
	viccy2_wr(0, reg);
	return viccy2_rd(1);
}

static void tick(alarm_context_t *ctx) {
	advance_clock(ctx, 20000);
}

static void setup(alarm_context_t *ctx) {
	int i;
	memset(memory, 0, sizeof(memory));
	memset(pixels, 0, GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT * sizeof(*pixels));
	irq = updates = 0;
	alarm_context_init(ctx, "test");
	viccy2_init(ctx, memory, 1);
	put(32, 0x10);
	put(8, 0x83);		/* 80 columns: r1 is not doubled */
	put(1, 1);
	put(6, 1);
	put(9, 0);
	put(10, 0x20);
	put(12, 0x80);
	put(13, 0);
	put(20, 0xc0);
	put(21, 0);
	put(22, 8);
	put(23, 0);
	put(26, 0x12);
	put(28, 0xe0);
	put(33, 0x43);
	put(34, 5);
	put(38, 5);
	put(39, 25);
	for (i = 0; i < 16; i++) put(64 + i, 0x10 + i);
	memory[0x8000] = 1;
	memory[0xe010] = 0x80;
}

static void test_registers(void) {
	alarm_context_t ctx;
	setup(&ctx);
	viccy2_wr(2, 20);
	viccy2_wr(3, 0x12);
	viccy2_wr(3, 0x34);
	assert(viccy2_rd(2) == 22);
	assert(get(20) == 0x12 && get(21) == 0x34);
	viccy2_wr(2, 20);
	assert(viccy2_peek(3) == 0x12 && viccy2_rd(2) == 20);
	assert(viccy2_rd(3) == 0x12 && viccy2_rd(2) == 21);
	viccy2_wr(0x85, 7);
	assert(get(1) == 1);
	put(32, 0x50);
	viccy2_wr(0x85, 7);
	assert(get(1) == 7 && viccy2_rd(0x85) == 7);
	put(40, 1);
	put(12, 0x56);
	assert(get(12) == 0x56);
	put(40, 0);
	assert(get(12) == 0x80);
	put(35, 1);
	tick(&ctx);
	assert(irq && (get(36) & 0x81) == 0x81);
	put(36, 1);
	assert(!irq && !(get(36) & 1));
}

/* $e890-$e8df are only registers (and no bus accesses) when they are memory mapped */
static void test_selected(void) {
	alarm_context_t ctx;
	setup(&ctx);
	assert(!viccy2_is_selected(0xe87f) && viccy2_is_selected(0xe880));
	assert(viccy2_is_selected(0xe88f) && !viccy2_is_selected(0xe890));
	put(32, 0x50);
	assert(viccy2_is_selected(0xe88f) && viccy2_is_selected(0xe890));
	assert(viccy2_is_selected(0xe8df) && !viccy2_is_selected(0xe8e0));
	put(32, 0x10);
	assert(!viccy2_is_selected(0xe890));
}

static void test_text_modes(void) {
	alarm_context_t ctx;
	setup(&ctx);
	tick(&ctx);
#ifndef VICCY2_USE_SDL
	assert(updates == 1);
#endif
	assert(AT(0) == 0x11 && AT(1) == 0x12);
	assert(AT(8) == 0x15);
	put(32, 0x11);
	memory[0xc000] = 0x86;
	memory[0xf010] = 0x40;
	tick(&ctx);
	/* attribute bit 7 selects the other character set */
	assert(AT(0) == 0x12 && AT(1) == 0x16);
	viccy2_set_charset(1);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x12);
	viccy2_set_charset(0);
	put(32, 0x14);
	memory[0xc000] = 0x76;
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x17);
	put(32, 0x15);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0x1b;
	tick(&ctx);
	assert(AT(0) == 0x12 && AT(1) == 0x12);
	assert(AT(2) == 0x13 && AT(3) == 0x13);
	assert(AT(4) == 0x14 && AT(5) == 0x14);
	assert(AT(6) == 0x16 && AT(7) == 0x16);
	/* without attribute bit 5, the character has single pixels */
	memory[0xc000] = 0x06;
	tick(&ctx);
	assert(AT(2) == 0x12 && AT(3) == 0x16 && AT(4) == 0x16);
	assert(AT(5) == 0x12 && AT(6) == 0x16 && AT(7) == 0x16);
	memory[0xc000] = 0x46;		/* reverse */
	tick(&ctx);
	assert(AT(2) == 0x16 && AT(3) == 0x12 && AT(5) == 0x16);
	/* the background is r26, not attribute bits 4-7 */
	memory[0xc000] = 0x76;
	tick(&ctx);
	assert(AT(0) == 0x12 && AT(2) == 0x13 && AT(4) == 0x14 && AT(6) == 0x16);
	memory[0xc000] = 0x26;
	put(8, 3);		/* 40 columns now, and half a column in r1 */
	put(1, 1);
	tick(&ctx);
	assert(AT(2) == 0x12 && AT(3) == 0x12);
	assert(AT(4) == 0x13 && AT(7) == 0x13);
	assert(AT(8) == 0x14 && AT(11) == 0x14);
	assert(AT(12) == 0x16 && AT(15) == 0x16);
	put(8, 0x83);
	put(1, 1);
	put(22, 5);
	tick(&ctx);
	assert(AT(4) == 0x14 && AT(5) == 0x14 && AT(6) == 0x12);
	put(22, 8);
	put(32, 0x11);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0;
	put(29, 0);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(7) == 0x16);
	memory[0xc000] = 0x46;
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(7) == 0x16);
	memory[0xc000] = 6;
	put(14, 0x80);
	put(15, 0);
	put(10, 0);
	put(11, 1);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(7) == 0x16);
	put(10, 0x20);
	put(32, 0x15);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0x1b;
	put(25, 1);
	tick(&ctx);
	/* left of the shifted character, the shift register is filled with ones.
	   The colour is the one last fetched, i.e. from the line above the window */
	assert(AT(0) == 0x10 && AT(1) == 0x12 && AT(3) == 0x13);
	viccy2_set_control(0x80);
	tick(&ctx);
	assert(AT(0) == 0x15);
}

static void test_bitmap_and_sprite(void) {
	alarm_context_t ctx;
	setup(&ctx);
	memory[0x8000] = 0x80;
	put(32, 0x12);
	tick(&ctx);
	assert(AT(0) == 0x11 && AT(1) == 0x12);
	/* the underline, reverse and blink attributes also apply to the bitmap */
	memory[0xc000] = 0x26;
	put(32, 0x13);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x16);
	memory[0xc000] = 6;
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x12);
	memory[0xc000] = 0x76;
	put(32, 0x16);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x17);
	put(32, 0x17);
	memory[0x8000] = 0x1b;
	memory[0xc000] = 0x76;
	tick(&ctx);
	assert(AT(0) == 0x17 && AT(2) == 0x13);
	assert(AT(4) == 0x14 && AT(6) == 0x16);
	put(32, 0x10);
	memory[0x8000] = 1;
	put(63, 6);
	put(64, 9);
	put(63, 4);
	put(67, 0x41);
	put(64, 47); put(65, 24); put(66, 0);	/* fine mode: x = 47 - 40, rasterline 24 + 2 */
	memory[0x97f8] = 1;
	memory[0x8040] = 0x80;
	tick(&ctx);
	assert(AT(0) == 0x19 && (get(45) & 1));
	put(67, 0x51);
	tick(&ctx);
	assert(AT(0) == 0x11);
	put(46, 3);
	put(47, 4);
	memory[0x8040] = 0x1b;
	put(67, 0x49);
	tick(&ctx);
	assert(AT(0) == 0x11 && AT(1) == 0x12);
	assert(AT(2) == 0x13 && AT(3) == 0x13);
	assert(AT(4) == 0x19 && AT(5) == 0x19);
	assert(AT(6) == 0x14 && AT(7) == 0x14);
}

static void test_raster_split(void) {
	alarm_context_t ctx;
	setup(&ctx);
	put(6, 3);
	put(30, ORIGIN_LINE);	/* takes effect in the line after the match */
	put(31, 0);
	put(40, 1);
	put(12, 0x81);
	put(13, 0);
	put(40, 0x80);
	memory[0x8100] = 2;
	memory[0xe020] = 0x40;
	tick(&ctx);
	assert(AT(0) == 0x11 && AT(1) == 0x12);
	assert(AT(GRAPHLIB_WIDTH) == 0x12 &&
	       AT(GRAPHLIB_WIDTH + 1) == 0x11);

	alarm_context_init(&ctx, "headless");
	viccy2_init(&ctx, memory, 0);
	put(8, 2);		/* interlace: match on even lines, too */
	put(35, 1);		/* raster match on line 0 */
	advance_clock(&ctx, 19990);
	assert(!irq);
	advance_clock(&ctx, 11);
	assert(irq && (get(36) & 1));
	put(36, 1);
	assert(!irq);
}

static void next_line(alarm_context_t *ctx) {
	assert(ctx->next_alarm && ctx->next_alarm->clk > ctx->clk);
	advance_clock(ctx, ctx->next_alarm->clk - ctx->clk);
}

static void test_midframe_resolution_switch(void) {
	alarm_context_t ctx;
	int y;
	setup(&ctx);
	put(8, 0x80);
	put(6, 3);
	put(9, 7);
	put(23, 8);	/* first row of a character that is blank */
	memory[0x8001] = 2;
	memory[0x8002] = 3;
	for (y = 0; y < 8; y++) {
		memory[0xe010 + y] = 0x80;
		memory[0xe020 + y] = 0x40;
		memory[0xe030 + y] = 0x20;
	}
	for (y = 0; y < ORIGIN_LINE + 16; y++) next_line(&ctx);
	put(8, 0x83);
	for (y = 0; y < 8; y++) next_line(&ctx);
	put(8, 0x80);
	for (y = 0; y < 16; y++) next_line(&ctx);
	for (y = 0; y < 16; y++)
		assert(AT(y * GRAPHLIB_WIDTH) == (y % 2 ? 0 : 0x11));
	for (y = 16; y < 24; y++) {
		assert(AT(y * GRAPHLIB_WIDTH) == 0x12);
		assert(AT(y * GRAPHLIB_WIDTH + 1) == 0x11);
	}
	for (y = 24; y < 40; y++)
		assert(AT(y * GRAPHLIB_WIDTH + 2) == (y % 2 ? 0 : 0x11));

	setup(&ctx);
	put(8, 0x80);
	put(9, 1);
	put(23, 2);
	memory[0xe010] = 0x80;
	memory[0xe011] = 0x40;
	for (y = 0; y < ORIGIN_LINE; y++) next_line(&ctx);
	put(8, 0x83);		/* in the first line of the display */
	next_line(&ctx);
	next_line(&ctx);
	assert(AT(0) == 0x11);
	assert(AT(GRAPHLIB_WIDTH) == 0x12);
	assert(AT(GRAPHLIB_WIDTH + 1) == 0x11);
}

static void test_raster_coordinates_and_sync(void) {
	alarm_context_t ctx;
	int i;
	setup(&ctx);
	put(6, 2);
	put(39, 34);
	put(30, 35);
	put(35, 1);
	memory[0x8001] = 1;
	for (i = 0; i < 35; i++) next_line(&ctx);
	/* the start of rasterline 35 */
	assert(irq && get(30) == 35 && get(31) == 0);
	next_line(&ctx);
	/* rasterline 35 is the first of the display, and line 35 - 18 on screen */
	assert(PIXEL(ORIGIN_X, 17) == 0x11);
	assert(PIXEL(ORIGIN_X, 16) == 0x15);
	put(26, 0x62);
	/* r37 bit 6 is 0 during the horizontal sync only */
	advance_clock(&ctx, 15);
	assert(get(37) & 0x40);
	for (i = 0; get(37) & 0x40; i++) {
		assert(i < 32);
		advance_clock(&ctx, 1);
	}
	for (i = 0; !(get(37) & 0x40); i++) {
		assert(i < 6);
		advance_clock(&ctx, 1);
	}
	assert(i > 0);
	next_line(&ctx);
	assert(PIXEL(ORIGIN_X, 18) == 0x16);
}

static void test_split_match_latched(void) {
	alarm_context_t ctx;
	int i;
	setup(&ctx);
	put(6, 20);
	put(30, ORIGIN_LINE + 10);
	put(40, 1);
	put(12, 0x81);
	put(13, 0);
	put(40, 0x80);
	memory[0x8100] = 1;
	for (i = 0; i < ORIGIN_LINE + 11; i++) next_line(&ctx);
	put(30, ORIGIN_LINE + 30);
	next_line(&ctx);
	assert(AT(11 * GRAPHLIB_WIDTH) == 0x11);
}

static const uchar *text_seen;
static int text_frames;
static uchar text_copy[VICCY2_TEXT_ROWS * VICCY2_TEXT_COLS];

static void text_cb(const uchar *cells) {
	memcpy(text_copy, cells, sizeof(text_copy));
	text_seen = text_copy;
	text_frames++;
}

static void run_frame(alarm_context_t *ctx) {
	int n = text_frames, i;
	for (i = 0; i < 700 && text_frames == n; i++) next_line(ctx);
	assert(text_frames == n + 1);
}

static void test_text_callback(void) {
	alarm_context_t ctx;
	setup(&ctx);
	viccy2_set_text_callback(text_cb);
	put(1, 2);
	put(6, 2);
	put(12, 0x90);
	put(13, 0);
	memory[0x9000] = 1; memory[0x9001] = 2;
	memory[0x9002] = 3; memory[0x9003] = 4;
	run_frame(&ctx);
	run_frame(&ctx);
	assert(text_seen[0] == 1 && text_seen[1] == 2);
	assert(text_seen[VICCY2_TEXT_COLS] == 3 && text_seen[VICCY2_TEXT_COLS + 1] == 4);
	assert(text_seen[2] == 0x20 && text_seen[2 * VICCY2_TEXT_COLS] == 0x20);
	put(27, 1);
	put(12, 0xa0);
	memory[0xa000] = 5; memory[0xa001] = 6;
	memory[0xa003] = 7; memory[0xa004] = 8;
	run_frame(&ctx);
	run_frame(&ctx);
	assert(text_seen[0] == 5 && text_seen[1] == 6);
	assert(text_seen[VICCY2_TEXT_COLS] == 7 && text_seen[VICCY2_TEXT_COLS + 1] == 8);
	viccy2_set_text_callback(NULL);
}

static void test_defaults(void) {
	alarm_context_t ctx;
	int x, y, first_x = -1, first_y = -1, last_x = 0, last_y = 0;
	memset(memory, 0, sizeof(memory));
	memset(pixels, 0, GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT * sizeof(*pixels));
	alarm_context_init(&ctx, "defaults");
	viccy2_init(&ctx, memory, 1);
	put(34, 5);
	put(8, 2);		/* interlace: no dark lines */
	put(5, 0);
	assert(get(1) == 40);
	tick(&ctx);
	tick(&ctx);
	/* position of the default 40x25 text display as on the real machine */
	for (y = 0; y < GRAPHLIB_HEIGHT; y++)
		for (x = 0; x < GRAPHLIB_WIDTH; x++)
			if (pixels[y * GRAPHLIB_WIDTH + x] != pixels[0]) {
				if (first_x < 0 || x < first_x) first_x = x;
				if (first_y < 0) first_y = y;
				last_x = x; last_y = y;
			}
	assert(first_x == 39 && last_x == 39 + 639);
	assert(first_y == 63 && last_y == 63 + 399);
}

#ifndef VICCY2_USE_SDL
/*
 * The setup of software/utilities/geoex.bas. The expected positions are from a
 * simulation of the FPGA sources (Video entity in VideoColorVGA.vhd).
 */
static void geoex(alarm_context_t *ctx) {
	static const uchar init[] = {
		0, 40, 0, 0, 0, 0, 25, 0,  0, 7, 32, 7, 144, 0, 16, 0,
		0, 0, 0, 0, 208, 0, 9, 15,  0, 0, 80, 0, 0, 7, 0, 0,
		20, 15, 5, 0, 127, 0, 9, 79,  0, 0
	};
	static const uchar sprite[7][3] = {
		{27, 28, 0}, {91, 28, 1}, {27, 228, 0}, {91, 228, 1},
		{186, 1, 0}, {15, 130, 0}, {186, 0, 16}
	};
	int i;
	memset(memory, 0, sizeof(memory));
	memset(pixels, 0, GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT * sizeof(*pixels));
	alarm_context_init(ctx, "geoex");
	viccy2_init(ctx, memory, 1);
	memset(memory + 0xd000, 0x2f, 0x2000);	/* white on dark blue */
	memset(memory + 0x9400, 0xff, 63);
	memset(memory + 0x97f8, 80, 8);
	for (i = 0; i < 32; i++) put(64 + i, 0x10 + i);
	put(32, 20);
	for (i = 0; i < (int)sizeof(init); i++) put(i, init[i]);
	put(42, 0x97);
	put(63, 4);
	for (i = 0; i < 7; i++) {
		put(64 + i * 4, sprite[i][0]);
		put(65 + i * 4, sprite[i][1]);
		put(66 + i * 4, sprite[i][2]);
		put(67 + i * 4, 0x21);
	}
	put(63, 6);
	for (i = 0; i < 7; i++) put(64 + i, 8 + i);
	put(63, 4);
}

static void check_box(int colour, int x0, int x1, int y0, int y1) {
	int x, y, fx = GRAPHLIB_WIDTH, lx = -1, fy = GRAPHLIB_HEIGHT, ly = -1;
	for (y = 0; y < GRAPHLIB_HEIGHT; y++)
		for (x = 0; x < GRAPHLIB_WIDTH; x++)
			if (PIXEL(x, y) == colour) {
				if (x < fx) fx = x;
				if (x > lx) lx = x;
				if (y < fy) fy = y;
				if (y > ly) ly = y;
			}
	if (fx != x0 || lx != x1 || fy != y0 || ly != y1)
		fprintf(stderr, "colour %02x: x %d-%d y %d-%d\n", colour, fx, lx, fy, ly);
	assert(fx == x0 && lx == x1 && fy == y0 && ly == y1);
}

static void frames(alarm_context_t *ctx, int n) {
	n += updates;
	while (updates < n) next_line(ctx);
}

static void test_geoex(void) {
	alarm_context_t ctx;
	int x, y;
	geoex(&ctx);
	put(8, 2);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 62, 461);	/* display window */
	check_box(0x18, 15, 62, 40, 81);	/* sprites around its corners */
	check_box(0x19, 655, 702, 40, 81);
	check_box(0x1a, 15, 62, 440, 481);
	check_box(0x1b, 655, 702, 440, 481);
	check_box(0x1c, 333, 380, 0, 27);
	check_box(0x1d, 0, 38, 244, 285);
	check_box(0x1e, 333, 380, 496, 537);

	/* bit 0 of R39 also moves the sprites, so their pixels stay lined up with the display */
	put(39, 80);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 63, 462);
	check_box(0x18, 15, 62, 41, 82);
	put(39, 79);

	/* no interlace: every second line is dark, also in border and sprites */
	put(8, 0);
	frames(&ctx, 2);
	for (y = 0; y < GRAPHLIB_HEIGHT; y++)
		for (x = 0; x < GRAPHLIB_WIDTH; x++)
			assert((PIXEL(x, y) == 0) == (y & 1));
	check_box(0x18, 15, 62, 40, 80);

	/* 80 columns: same window with 80 characters, sprites do not move */
	assert(get(1) == 40);
	put(8, 0x82);
	assert(get(1) == 80 && get(64) == 54 && get(68) == 182 && get(70) == 2);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 62, 461);
	check_box(0x18, 15, 62, 40, 81);
	check_box(0x19, 655, 702, 40, 81);
	put(64, 55);			/* bit 0 only counts in fine mode */
	frames(&ctx, 2);
	check_box(0x18, 15, 62, 40, 81);
	put(67, 0x61);
	frames(&ctx, 2);
	check_box(0x18, 15, 38, 40, 81);

	/* 60 Hz */
	assert(shown == GRAPHLIB_HEIGHT);
	put(8, 0x42);
	assert(get(1) == 40);
	frames(&ctx, 2);
	assert(shown == GRAPHLIB_HEIGHT_60HZ);
	check_box(0x12, 39, 678, 36, 435);
	check_box(0x19, 655, 702, 14, 55);

	/* a window beyond the bottom does not wrap to the top */
	put(8, 2);
	put(6, 40);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 62, GRAPHLIB_HEIGHT - 1);

	assert(shown == GRAPHLIB_HEIGHT);
}

/* r24 bit 4 hides the first and last character row, also with vertical scroll */
static void test_vertical_border(void) {
	alarm_context_t ctx;
	geoex(&ctx);
	put(8, 2);
	put(24, 0x10);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 78, 445);
	put(24, 0x13);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 78, 445);
	put(9, 8);			/* 9 lines per character */
	put(24, 0x15);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 80, 493);
	put(9, 7);
	put(8, 3);			/* double resolution */
	put(24, 0x12);
	frames(&ctx, 2);
	check_box(0x12, 39, 678, 70, 253);
}

/* first line with the alternate palette (border colour 0x15 -> 0x25) */
static int palette_split_line(alarm_context_t *ctx) {
	int y;
	frames(ctx, 2);
	for (y = 0; y < GRAPHLIB_HEIGHT; y++)
		if (PIXEL(719, y) == 0x25) return y;
	return -1;
}

/* without interlace, bit 0 of the raster match value is ignored */
static void test_raster_match_interlace(void) {
	alarm_context_t ctx;
	int i;
	geoex(&ctx);
	put(39, 80);			/* odd rasterlines are the visible ones */
	put(31, 1);			/* rasterline 336 is line 318 on screen */
	put(40, 0x10);
	for (i = 0; i < 2; i++) {
		put(30, 80 + i);
		put(8, 0);
		assert(palette_split_line(&ctx) == 319);
		put(8, 2);
		assert(palette_split_line(&ctx) == 318 + i);
	}
	/* the interrupt comes on the odd line, too */
	put(8, 0);
	put(30, 80);
	frames(&ctx, 1);
	put(36, 1);
	put(35, 1);
	while (!irq) next_line(&ctx);
	assert(get(30) == 81 && get(31) == 1);
}

/* writing r9 in compatibility mode sets the vertical position */
static void test_compat_position(void) {
	alarm_context_t ctx;
	alarm_context_init(&ctx, "compat");
	viccy2_init(&ctx, memory, 1);
	put(9, 9);
	assert(get(9) == 8 && get(39) == 60);
	put(9, 7);
	assert(get(9) == 7 && get(39) == 80);
	put(32, 0x10);
	put(39, 70);
	put(9, 8);
	assert(get(9) == 8 && get(39) == 70);
}
#endif

/* -H CPLD: only R9 and R12, no colour, 640x480 60 Hz */
static void test_cpld(void) {
	alarm_context_t ctx;
	viccy2_set_cpld(1);
	setup(&ctx);
	assert(viccy2_is_cpld() && viccy2_frame_rate() == 60);
	put(12, 0x04);			/* character memory at $8400 */
	put(9, 7);
	put(1, 20);			/* not emulated: ignored */
	assert(get(1) == 0xff && get(12) == 0xff);	/* write only */
	memory[0x8400] = 1;		/* character 1 in the top left corner */
	memory[0x0010] = 0x80;		/* its first pixel row: leftmost pixel */
	tick(&ctx);
	/* origin x = 40, display line 40 (+8 in the framebuffer); 40 columns: 2x wide */
	assert(pixels[48 * GRAPHLIB_WIDTH + 40] == 0xff);
	assert(pixels[48 * GRAPHLIB_WIDTH + 41] == 0xff);
	assert(pixels[48 * GRAPHLIB_WIDTH + 42] == 0x00);
	/* $e800 bit 7: video off */
	viccy2_set_control(0x80);
	memset(pixels, 0, GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT * sizeof(*pixels));
	tick(&ctx);
	assert(pixels[48 * GRAPHLIB_WIDTH + 40] == 0x00);
	viccy2_set_control(0);
	viccy2_set_cpld(0);
}

int main(void) {
#ifdef VICCY2_USE_SDL
	if (graphlib_init() != 0) return 1;
	pixels = graphlib_get_framebuffer();
	assert(pixels != NULL);
#endif
	test_registers();
	test_selected();
	test_text_modes();
	test_bitmap_and_sprite();
	test_raster_split();
	test_raster_coordinates_and_sync();
	test_midframe_resolution_switch();
	test_split_match_latched();
	test_text_callback();
	test_defaults();
#ifndef VICCY2_USE_SDL
	test_geoex();
	test_vertical_border();
	test_raster_match_interlace();
	test_compat_position();
#endif
	test_cpld();
#ifdef VICCY2_USE_SDL
	graphlib_cleanup();
#endif
	puts("viccy2 tests passed");
	return 0;
}
