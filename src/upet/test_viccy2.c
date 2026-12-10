#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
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
	put(38, 0);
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
	assert(pixels[0] == 0x11 && pixels[1] == 0x12);
	assert(pixels[8] == 0x15);
	put(32, 0x11);
	memory[0xc000] = 0x86;
	memory[0xf010] = 0x40;
	tick(&ctx);
	assert(pixels[0] == 0x12 && pixels[1] == 0x16);
	viccy2_set_charset(1);
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[1] == 0x12);
	viccy2_set_charset(0);
	put(32, 0x14);
	memory[0xc000] = 0x76;
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[1] == 0x17);
	put(32, 0x15);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0x1b;
	tick(&ctx);
	assert(pixels[0] == 0x12 && pixels[2] == 0x13);
	assert(pixels[4] == 0x14 && pixels[6] == 0x16);
	put(32, 0x11);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0;
	put(29, 0);
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[7] == 0x16);
	memory[0xc000] = 0x46;
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[7] == 0x16);
	memory[0xc000] = 6;
	put(14, 0x80);
	put(15, 0);
	put(10, 0);
	put(11, 1);
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[7] == 0x16);
	put(10, 0x20);
	put(32, 0x15);
	memory[0xc000] = 0x26;
	memory[0xe010] = 0x1b;
	put(25, 1);
	tick(&ctx);
	assert(pixels[0] == 0x12 && pixels[3] == 0x13);
	viccy2_set_control(0x80);
	tick(&ctx);
	assert(pixels[0] == 0x15);
}

static void test_bitmap_and_sprite(void) {
	alarm_context_t ctx;
	setup(&ctx);
	memory[0x8000] = 0x80;
	put(32, 0x12);
	tick(&ctx);
	assert(pixels[0] == 0x11 && pixels[1] == 0x12);
	memory[0xc000] = 0x76;
	put(32, 0x13);
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[1] == 0x12);
	put(32, 0x16);
	tick(&ctx);
	assert(pixels[0] == 0x16 && pixels[1] == 0x17);
	put(32, 0x17);
	memory[0x8000] = 0x1b;
	memory[0xc000] = 0x76;
	tick(&ctx);
	assert(pixels[0] == 0x17 && pixels[2] == 0x13);
	assert(pixels[4] == 0x14 && pixels[6] == 0x16);
	put(32, 0x10);
	memory[0x8000] = 1;
	put(63, 6);
	put(64, 9);
	put(63, 4);
	put(64, 0); put(65, 0); put(66, 0); put(67, 1);
	memory[0x97f8] = 1;
	memory[0x8040] = 0x80;
	tick(&ctx);
	assert(pixels[0] == 0x19 && (get(45) & 1));
	put(67, 0x11);
	tick(&ctx);
	assert(pixels[0] == 0x11);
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
	assert(pixels[0] == 0x11 && pixels[1] == 0x12);
	assert(pixels[GRAPHLIB_WIDTH] == 0x12 &&
	       pixels[GRAPHLIB_WIDTH + 1] == 0x11);

	alarm_context_init(&ctx, "headless");
	viccy2_init(&ctx, memory, 0);
	put(35, 1);
	advance_clock(&ctx, 1);
	assert(irq && (get(36) & 1));
	put(36, 1);
	assert(!irq);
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
#ifdef VICCY2_USE_SDL
	graphlib_cleanup();
#endif
	puts("viccy2 tests passed");
	return 0;
}
