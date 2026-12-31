#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lib65816/cpu.h"
#include "lib65816/cpuevent.h"
#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "emu65816.h"
#include "mem.h"
#include "upetmem.h"
#include "ctrl.h"
#include "graphlib.h"
#include "viccy2.h"

static graphlib_pixel_t pixels[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static jmp_buf finished;
static int selected, mode3, mode3_exit, scroll_writes, mc_writes, later_writes;
static int mode3_seen, display_frames;
static int frame_irq_mask, scroll_frames, scroll_incomplete, row50_frames;
static int multicolour_frames, row50_glyph_frames;
static alarm_t stop_alarm;
FILE *flog;
void timer_handler(word32 timestamp);

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
trap_t *add_cpu_trap(bank_t *b, saddr a, void (*f)(CPU *, scnt), const char *n) {
	(void)b; (void)a; (void)f; (void)n; return NULL;
}
trap_t *rm_cpu_trap(bank_t *b, saddr a) { (void)b; (void)a; return NULL; }
trap_t *add_mem_trap(bank_t *b, saddr a, void (*f)(CPU *, scnt), const char *n) {
	(void)b; (void)a; (void)f; (void)n; return NULL;
}
trap_t *rm_mem_trap(bank_t *b, saddr a) { (void)b; (void)a; return NULL; }
scnt bank_cpu_peek(bank_t *b, saddr a) { (void)b; (void)a; return 0; }
void bank_cpu_poke(bank_t *b, saddr a, scnt v) { (void)b; (void)a; (void)v; }
scnt bank_mem_peek(bank_t *b, saddr a) { (void)b; (void)a; return 0; }
void bank_mem_poke(bank_t *b, saddr a, scnt v) { (void)b; (void)a; (void)v; }
void mon_register_bank(bank_t *b) { (void)b; }
int monflag;
void mon_line(CPU *c) { (void)c; monflag = 0; }
void speed_init(alarm_context_t *ctx, int hz, int ms) { (void)ctx; (void)hz; (void)ms; }
void vmem_set(uchar *v, scnt mask) { (void)v; (void)mask; }
void wrvid(scnt a, scnt v) { (void)a; (void)v; }
void vset_width(scnt w) { (void)w; }
void spi_ipl(uchar *v) { (void)v; }
graphlib_pixel_t *graphlib_get_framebuffer(void) { return pixels; }
void graphlib_update(void) {
	/* bit pairs 00 (r26), 01, 10 (r33) and 11 (attribute b0-3) */
	static const uchar expected[] = {0, 0, 0xff, 0xff, 0, 0, 0x49, 0x49};
	const uchar *cell = pixels + 192 * GRAPHLIB_WIDTH + 39 + 43 * 8;
	display_frames++;
	if ((frame_irq_mask & 7) == 7) scroll_frames++;
	else if ((frame_irq_mask & 6) == 6) scroll_incomplete++;
	if ((frame_irq_mask & 24) == 24) row50_frames++;
	if ((frame_irq_mask & 24) == 24) {
		/* The start of the glyph in 50 row mode depends on the IRQ latency:
		   look for its first five pixel rows, each one rasterline high. */
		int x, y, line, matches = 0;
		for (line = 309; line < 320 && !matches; line++) {
			matches = 1;
			for (y = 0; y < 5; y++) {
				const uchar *row = pixels + (line + y) * GRAPHLIB_WIDTH + 39 + 13 * 8;
				for (x = 0; x < 8; x++)
					if (row[x] != (x == y ? 0x5c : 0)) matches = 0;
			}
		}
		row50_glyph_frames += matches;
	}
	if (!memcmp(cell, expected, sizeof(expected))) multicolour_frames++;
	frame_irq_mask = 0;
}
int graphlib_poll_events(void) { return 0; }
void graphlib_set_height(int height) { (void)height; }
int graphlib_get_height(void) { return GRAPHLIB_HEIGHT; }

void io_wr(scnt addr, scnt value) {
	if ((addr & 0xf0) == 0) {
		if ((addr & 8) == 0) ctrl_wr(addr, value);
	} else if (addr & 0x80) {
		int port = addr & 0x7f;
		if (port == 0 || port == 2) selected = value & 0x7f;
		else if (port == 1 || port == 3) {
			if (selected == 36 && value == 127) {
				int line;
				viccy2_wr(0, 30);
				line = viccy2_rd(1);
				viccy2_wr(0, 31);
				line |= viccy2_rd(1) << 8;
				viccy2_wr(0, selected);
				/* set to 2, but comes on the odd line without interlace */
				if (line == 3) frame_irq_mask |= 1;
				if (line == 117) frame_irq_mask |= 2;
				if (line == 135) frame_irq_mask |= 4;
				if (line == 327) frame_irq_mask |= 8;
				if (line == 336) frame_irq_mask |= 16;
			}
			if (selected == 8 && value == 0x83) { mode3++; mode3_seen = 1; }
			if (selected == 8 && value == 0x80 && mode3_seen) mode3_exit++;
			if (selected == 24 && value) scroll_writes++;
			if (selected == 32 && value == 0x15) mc_writes++;
			if (selected == 40 && (value & 0xe2) == 0xe2 && mode3_seen) later_writes++;
		}
		viccy2_wr(addr, value);
		if (port == 3) selected = (selected + 1) & 0x7f;
	}
}
scnt io_rd(scnt addr) {
	if ((addr & 0x80) != 0) return viccy2_rd(addr);
	return 0;
}
scnt io_peek(scnt addr) {
	if ((addr & 0x80) != 0) return viccy2_peek(addr);
	return 0;
}

static void stop_cb(alarm_t *alarm, CLOCK now) {
	(void)alarm; (void)now;
	longjmp(finished, 1);
}

int main(int argc, char **argv) {
	/* PET IRQ prologue and a minimal chained handler. */
	static const uchar irq_entry[] = {0x48, 0xda, 0x5a, 0x6c, 0x90, 0x00};
	static const uchar irq_tail[] = {0xe6, 0x09, 0xd0, 0x02, 0xe6, 0x08,
					 0x7a, 0xfa, 0x68, 0x40};
	static const uchar wait_code[] = {0xa2,0x00,0xa0,0x00,0xea,0xa9,0x32,0x38,0xe9,0x01,0xd0};
	unsigned char demo[65536];
	FILE *f;
	long n, i, wait_offset = -1;
	unsigned int start;
	CPU *cpu;

	assert(argc == 2);
	f = fopen(argv[1], "rb");
	assert(f);
	n = (long)fread(demo, 1, sizeof(demo), f);
	assert(!ferror(f) && n > 2);
	fclose(f);
	start = demo[0] | (demo[1] << 8);
	assert(start + n - 2 < 0xff00);
	for (i = 2; i + (long)sizeof(wait_code) <= n; i++)
		if (memcmp(demo + i, wait_code, sizeof(wait_code)) == 0) {
			assert(wait_offset < 0);
			wait_offset = i;
		}
	assert(wait_offset >= 0);
	/* Keep each demonstration active for several frames, not seconds. */
	demo[wait_offset + 1] = 1;
	demo[wait_offset + 3] = 200;

	mem_init();
	mem_start();
	for (i = 2; i < n; i++) setbyt(start + i - 2, demo[i]);
	for (i = 0; i < (long)sizeof(irq_entry); i++) setbyt(0xff00 + i, irq_entry[i]);
	for (i = 0; i < (long)sizeof(irq_tail); i++) setbyt(0xff40 + i, irq_tail[i]);
	setbyt(0x90, 0x40); setbyt(0x91, 0xff);
	setbyt(0xfffc, 0x10); setbyt(0xfffd, 0x04);
	setbyt(0xfffe, 0x00); setbyt(0xffff, 0xff);
	memset(mem_video_ram(), 0x1b, 0x2000);
	for (i = 0; i < 8; i++) mem_video_ram()[0x350 + i] = 0x80 >> i;
	mem_video_ram()[0x358] = 0;

	cpu = cpu_init("demo-test", 1000000, 20, 0, UPETPAGESMASK);
	{
		static const int expected[] = {100, 50, 25, 8};
		for (i = 0; i < 4; i++) {
			CPUEvent_initialize();
			cpu->bus->actx.clk = 0;
			ctrl_wr(0, 0xff);	/* as the boot code does */
			ctrl_wr(3, i);
			cpu_cycle_count = 100;
			timer_handler(0);
			assert(cpu->bus->actx.clk == expected[i]);
		}
		cpu->bus->actx.clk = 0;
		ctrl_wr(3, 0);
	}
	viccy2_init(&cpu->bus->actx, mem_video_ram(), 1);
	alarm_init(&stop_alarm, "stop", &cpu->bus->actx, stop_cb, 0, NULL);
	set_alarm_clock(&stop_alarm, 4000000);
	flog = stderr;
	if (!setjmp(finished)) cpu_run();
	fprintf(stderr, "frames=%d multicolour=%d scroll=%d 50-row=%d exits=%d later=%d\n",
	       display_frames, mc_writes, scroll_writes, mode3, mode3_exit, later_writes);
	fprintf(stderr, "complete scroll frames=%d incomplete=%d 50-row frames=%d glyph=%d multicolour frames=%d\n",
		scroll_frames, scroll_incomplete, row50_frames, row50_glyph_frames, multicolour_frames);
	assert(display_frames >= 100);
	assert(mc_writes >= 3 && scroll_writes >= 3);
	assert(mode3 >= 3 && mode3_exit >= 3 && later_writes >= 3);
	/* only where a part of the demo starts or ends in the middle of a frame */
	assert(scroll_frames >= 20 && scroll_incomplete * 10 <= scroll_frames);
	assert(row50_frames >= 20 && row50_glyph_frames >= 20 && multicolour_frames >= 20);
	puts("updemo integration test passed");
	return 0;
}
