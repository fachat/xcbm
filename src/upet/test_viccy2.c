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
#ifndef VICCY2_USE_SDL
graphlib_pixel_t *graphlib_get_framebuffer(void) { return pixels; }
void graphlib_update(void) { updates++; }
int graphlib_poll_events(void) { return 0; }
#endif

static void put(int reg, int value) {
	viccy2_wr(0, reg);
	viccy2_wr(1, value);
}

/* r38=3, r39=0 put the display origin at x=0, y=8 */
#define AT(i) pixels[8 * GRAPHLIB_WIDTH + (i)]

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
	put(8, 0x83);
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
	put(38, 3);
	put(39, 0);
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
	put(8, 3);
	tick(&ctx);
	assert(AT(2) == 0x12 && AT(3) == 0x12);
	assert(AT(4) == 0x13 && AT(7) == 0x13);
	assert(AT(8) == 0x14 && AT(11) == 0x14);
	assert(AT(12) == 0x16 && AT(15) == 0x16);
	put(8, 0x83);
	put(22, 5);
	tick(&ctx);
	assert(AT(4) == 0x14 && AT(5) == 0x12 && AT(6) == 0x12);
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
	assert(AT(0) == 0x12 && AT(3) == 0x13);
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
	memory[0xc000] = 0x76;
	put(32, 0x13);
	tick(&ctx);
	assert(AT(0) == 0x16 && AT(1) == 0x12);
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
	put(64, 0); put(65, 0); put(66, 0); put(67, 1);
	memory[0x97f8] = 1;
	memory[0x8040] = 0x80;
	tick(&ctx);
	assert(AT(0) == 0x19 && (get(45) & 1));
	put(67, 0x11);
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
	put(30, 1);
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
	put(35, 1);
	advance_clock(&ctx, 1);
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
	put(23, 7);
	memory[0x8001] = 2;
	memory[0x8002] = 3;
	for (y = 0; y < 8; y++) {
		memory[0xe010 + y] = 0x80;
		memory[0xe020 + y] = 0x40;
		memory[0xe030 + y] = 0x20;
	}
	for (y = 0; y < 16; y++) next_line(&ctx);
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
	put(23, 1);
	memory[0xe010] = 0x80;
	memory[0xe011] = 0x40;
	next_line(&ctx);
	put(8, 0x83);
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
	put(39, 10);
	put(30, 10);
	put(35, 1);
	memory[0x8001] = 1;
	for (i = 0; i <= 10; i++) next_line(&ctx);
	assert(irq && get(30) == 10 && get(31) == 0);
	assert(pixels[18 * GRAPHLIB_WIDTH] == 0x11);
	assert(pixels[10 * GRAPHLIB_WIDTH] == 0x15);
	put(26, 0x62);
	advance_clock(&ctx, ctx.next_alarm->clk - ctx.clk - 5);
	assert(!(get(37) & 0x40));
	advance_clock(&ctx, 1);
	assert(get(37) & 0x40);
	next_line(&ctx);
	assert(!(get(37) & 0x40));
	assert(pixels[19 * GRAPHLIB_WIDTH] == 0x16);
}

static void test_split_match_latched(void) {
	alarm_context_t ctx;
	int i;
	setup(&ctx);
	put(6, 20);
	put(30, 10);
	put(40, 1);
	put(12, 0x81);
	put(13, 0);
	put(40, 0x80);
	memory[0x8101] = 1;
	for (i = 0; i <= 10; i++) next_line(&ctx);
	put(30, 30);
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
	for (i = 0; i < 600 && text_frames == n; i++) next_line(ctx);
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
	put(5, 0);
	assert(get(1) == 40);
	tick(&ctx);
	tick(&ctx);
	/* default 40x25 text display is centred; border colour 5 is outside */
	for (y = 0; y < GRAPHLIB_HEIGHT; y++)
		for (x = 0; x < GRAPHLIB_WIDTH; x++)
			if (pixels[y * GRAPHLIB_WIDTH + x] != pixels[0]) {
				if (first_x < 0 || x < first_x) first_x = x;
				if (first_y < 0) first_y = y;
				last_x = x; last_y = y;
			}
	assert(first_x > 0 && first_y > 0);
	assert(abs(first_x - (GRAPHLIB_WIDTH - 1 - last_x)) <= 1);
	assert(abs(first_y - (GRAPHLIB_HEIGHT - 1 - last_y)) <= 1);
}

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
	test_text_modes();
	test_bitmap_and_sprite();
	test_raster_split();
	test_raster_coordinates_and_sync();
	test_midframe_resolution_switch();
	test_split_match_latched();
	test_text_callback();
	test_defaults();
	test_cpld();
#ifdef VICCY2_USE_SDL
	graphlib_cleanup();
#endif
	puts("viccy2 tests passed");
	return 0;
}
