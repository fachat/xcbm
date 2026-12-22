

#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "cpu.h"
#include "graphlib.h"
#include "viccy2.h"

#define VICCY_IRQ_MASK 0x08

static alarm_t v2_alarm;
static uchar *vram;
static graphlib_pixel_t *pixbuf;
static graphlib_pixel_t headless_pixels[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static int have_display;
static uchar regs[96], palette[32], sprite_colours[8];
/*
 * Sprite positions are kept in VGA pixels / rasterlines. As in the FPGA
 * (Sprite.vhd), the mode at the time of the register access decides whether
 * a register counts single or double pixels, so a later mode change does not
 * move the sprite.
 */
static unsigned int sprite_x[8], sprite_y[8];
static uchar sprite_ctrl[8];
/* R1 in 80 column units, whatever the current mode is (slots_per_line) */
static unsigned int slots_per_line;
static uchar alternate[5];
static uchar index_reg, control, charset;
static unsigned int rline, current_line, frame, line_fraction, raster_match, split_line;
static int split, irq_state;
static int cpld;		/* see below */
/* Character position advances independently of changes to the vertical pixel scale. */
static int display_started, display_row, display_line, display_phase;
/* odd rasterline of a line pair: not displayed when interlace is off */
static int rline_odd;

/*
 * Position of the 720 pixel wide visible area, as measured with a simulation
 * of the FPGA sources. x is the column of the visible area, y the rasterline
 * counter (R30/31), which starts at 0 above the visible area:
 *   display window: x = R38 * 8 - 33,  y = R39 + 1
 *   sprites:        x = xpos - 39 (fine mode: -40),
 *                   y = ypos + 2, where bit 0 of ypos is replaced by R39 bit 0
 */
#define WINDOW_X	(-33)
#define SPRITE_X	(-39)
#define SPRITE_X_FINE	(-40)

/* rasterlines per frame, incl. vertical blanking */
static unsigned int total_lines(void) {
	if (cpld) return 480;
	return (regs[8] & 0x40) ? 525 : 625;
}

static unsigned int visible_lines(void) {
	return (regs[8] & 0x40) ? 480 : 576;
}

/* number of rasterlines counted before the first visible one */
static unsigned int first_visible_line(void) {
	return (regs[8] & 0x40) ? 44 : 18;
}

static int is_80col(void) {
	return (regs[8] & 0x80) || (control & 2);
}

/* RGB332 approximations of the VDC reset palette. */
static const uchar default_palette[16] = {
	0x00, 0x49, 0x02, 0x4f, 0x10, 0x5c, 0x12, 0x5f,
	0x80, 0xe9, 0x82, 0xeb, 0x90, 0xfc, 0xb6, 0xff
};

/*
 * CPLD Micro-PET (-H CPLD): no Viccy. The CPLD only emulates CRTC R9 (pixel
 * rows per character - 1) and R12 (start address), at 640x480 60 Hz, without
 * colour. The video control register is at $e800:
 *   b0: 1 = hires, b1: 1 = 80 columns, b3: 1 = single pixel rows,
 *   b4: 0 = interlace (blank every second raster line), 1 = duplicate lines,
 *   b7: 1 = video disabled
 * R12 in character mode: b2-5 = A10-A13 of the character memory start (from
 * $8000 in the video bank), b6-7 = A13-A14 of the character generator.
 * In hires mode: b2-7 = A10-A15 of the hires data.
 * This is mapped onto the Viccy registers used by render_line().
 */
static uchar cpld_ctrl, cpld_r9 = 7, cpld_r12;

static void cpld_apply(void) {
	unsigned int base;
	int hires = cpld_ctrl & 0x01;

	control = (cpld_ctrl & 0x02) | (cpld_ctrl & 0x80);
	memset(regs, 0, 64);
	slots_per_line = 80;		/* 40 or 80 columns by control bit 1 */
	regs[6] = 25;
	regs[8] = 0x40 | ((cpld_ctrl & 0x08) ? 3 : ((cpld_ctrl & 0x10) ? 2 : 0));
	regs[9] = cpld_r9 & 15;
	regs[10] = 0x20;		/* no cursor */
	regs[22] = 8;
	regs[23] = 31;			/* all pixel rows of the character */
	regs[26] = 0xf0;
	regs[28] = (cpld_r12 & 0xc0) >> 1;
	regs[32] = 0x90 | (hires ? 0x02 : 0);
	regs[39] = 40;			/* centre 400 lines in 480 */
	base = hires ? ((cpld_r12 & 0xfc) << 8) : 0x8000 + ((cpld_r12 & 0x3c) << 8);
	regs[12] = base >> 8;
	regs[13] = base & 0xff;
	regs[14] = 0xff;		/* cursor address off screen */
}

void viccy2_set_cpld(int flag) {
	cpld = flag;
	if (cpld) cpld_apply();
}

int viccy2_is_cpld(void) { return cpld; }

void viccy2_set_control(uchar value) {
	if (cpld) {
		cpld_ctrl = value;
		cpld_apply();
		return;
	}
	control = value;
}
void viccy2_set_charset(uchar value) { charset = value & 1; }

static unsigned int address(const uchar *p) {
	return (p[0] << 8) | p[1];
}

static void update_irq(void) {
	int active = (regs[35] & regs[36] & 15) != 0;
	if (active != irq_state) {
		irq_state = active;
		cpu_set_irq(VICCY_IRQ_MASK, active);
	}
}

static uchar colour(unsigned int number, int alt) {
	return palette[(number & 15) + (alt ? 16 : 0)];
}

static void render_sprites(unsigned int y, uchar *dest, const uchar *foreground,
			   const uchar *border) {
	uchar occupied[GRAPHLIB_WIDTH] = {0};
	int sprite;
	for (sprite = 0; sprite < 8; sprite++) {
		int flags = sprite_ctrl[sprite], fine = flags & 0x40;
		/* Only the position depends on 80 columns / double resolution. A sprite
		   pixel is always two rasterlines high, and two pixels wide if not fine. */
		int xs = fine ? 1 : 2, ys = 2;
		int x0, y0, row, x;
		unsigned int data, pointer;
		if (!(flags & 1)) continue;
		x0 = fine ? (int)sprite_x[sprite] + SPRITE_X_FINE
			  : (int)(sprite_x[sprite] & ~1u) + SPRITE_X;
		y0 = ((sprite_y[sprite] & ~1u) | (regs[39] & 1)) + 2;
		if (flags & 2) xs *= 2;
		if (flags & 4) ys *= 2;
		row = ((int)y - y0) / ys;
		if ((int)y < y0 || row >= 21) continue;
		pointer = vram[((regs[42] << 8) | (0xf8 + sprite)) & 0xffff];
		data = ((regs[42] & 0xc0) << 8) | (pointer << 6);
		for (x = 0; x < 24 * xs; x++) {
			int screenx = x0 + x, bit = x / xs;
			unsigned int bits, value, col;
			if (screenx < 0 || screenx >= GRAPHLIB_WIDTH) continue;
			bits = vram[(data + row * 3 + bit / 8) & 0xffff];
			if (flags & 8) {
				value = (bits >> (6 - (bit & 6))) & 3;
				if (!value) continue;
				col = value == 1 ? regs[46] :
					value == 2 ? sprite_colours[sprite] : regs[47];
			} else {
				if (!(bits & (0x80 >> (bit & 7)))) continue;
				col = sprite_colours[sprite];
			}
			if (border[screenx]) { regs[43] |= 1 << sprite; regs[36] |= 8; }
			if (foreground[screenx]) { regs[45] |= 1 << sprite; regs[36] |= 2; }
			if (occupied[screenx]) {
				regs[44] |= occupied[screenx] | (1 << sprite);
				regs[36] |= 4;
			}
			if (!occupied[screenx] && (!border[screenx] || (flags & 0x20)) &&
			    (!(flags & 0x10) || !foreground[screenx]))
				dest[screenx] = colour(col, (flags & 0x80) != 0);
			occupied[screenx] |= 1 << sprite;
		}
	}
	update_irq();
}

static viccy2_text_callback_t text_callback;
static uchar text_cells[VICCY2_TEXT_ROWS * VICCY2_TEXT_COLS];

void viccy2_set_text_callback(viccy2_text_callback_t cb) {
	text_callback = cb;
}

static void capture_text_row(unsigned int base, int columns, int origin) {
	int n = columns > VICCY2_TEXT_COLS ? VICCY2_TEXT_COLS : columns;
	unsigned int start = base + (display_row - origin) * (columns + regs[27]);
	int i;
	for (i = 0; i < n; i++)
		text_cells[display_row * VICCY2_TEXT_COLS + i] = vram[(start + i) & 0xffff];
}

static void render_line(unsigned int y) {
	int x, col, row, line, sx, sy;
	int xscale = is_80col() ? 1 : 2;
	int yscale = (regs[8] & 1) ? 1 : 2;
	int columns = slots_per_line / xscale;
	int height = (regs[9] & 15) + 1;
	int left = cpld ? 40 : (regs[38] & 0x7f) * 8 + WINDOW_X;
	int top = cpld ? regs[39] : regs[39] + 1;
	int screen_width = columns * 8 * xscale;
	int screen_height = regs[6] * height * yscale;
	int mode = regs[32] & 7;
	int altpal = (regs[32] & 0x20) != 0;
	unsigned int base = address(&regs[12]), attrbase = address(&regs[20]);
	int video_row_origin = 0, attr_row_origin = 0;
	uchar hscroll = regs[25];
	/* Lines outside the visible area only advance the counters. */
	int screeny = cpld ? (int)((y + 8) % 480) : (int)y - (int)first_visible_line();
	int visible = screeny >= 0 && screeny < (int)visible_lines();
	uchar *dest = visible ? pixbuf + screeny * GRAPHLIB_WIDTH : NULL;
	uchar foreground[GRAPHLIB_WIDTH] = {0};
	uchar border[GRAPHLIB_WIDTH];

	if (y == 0) display_started = 0;
	else rline_odd = !rline_odd;
	if ((int)y == top) {
		display_started = 1;
		rline_odd = 0;
		display_row = display_line = display_phase = 0;
	}
	if (display_started && display_phase >= yscale) {
		display_phase = 0;
		if (++display_line >= height) {
			display_line = 0;
			display_row++;
		}
	}

	if (split) {
		if (regs[40] & 0x10) altpal = 1;
		if (regs[40] & 0x20)
			mode = ((regs[40] >> 2) & 1) |
			       (regs[40] & 2) | ((regs[40] >> 1) & 4);
		if ((int)split_line > top) {
			video_row_origin = ((int)split_line - top) / yscale / height;
			attr_row_origin = video_row_origin;
		}
		if (regs[40] & 0x80) base = address(&alternate[0]);
		else video_row_origin = 0;
		if (regs[40] & 0x40) attrbase = address(&alternate[2]);
		else attr_row_origin = 0;
		if (regs[41] & 0x40) hscroll = alternate[4];
	}

	if (text_callback && vram && display_started && !(mode & 2) &&
	    display_line == 0 && display_phase == 0 &&
	    display_row < regs[6] && display_row < VICCY2_TEXT_ROWS)
		capture_text_row(base, columns, video_row_origin);

	if (!visible) goto next_line;

	memset(border, 1, sizeof(border));
	memset(dest, colour(regs[34], altpal), GRAPHLIB_WIDTH);
	sy = (display_row * height + display_line) * yscale + display_phase;
	if (vram && (regs[32] & 0x10) && !(control & 0x80) &&
	    display_started && display_row < regs[6]) {
		line = display_row * height + display_line;
		if (split && (regs[41] & 0x80))
			line += (regs[41] & 15) - (((int)split_line - top) / yscale % height);
		line += regs[24] & 15;
		if (line < 0) line = 0;
		row = line / height;
		line %= height;
		for (x = 0; x < GRAPHLIB_WIDTH; x++) {
			unsigned int cell, dataaddr, bits, attr = 0;
			unsigned int fg = regs[26] >> 4, bg = regs[26] & 15;
			int pixel, bit, mc, reverse = 0;

			sx = x - left;
			if (sx < 0 || sx >= screen_width ||
			    ((hscroll & 0x10) && (sx < 8 * xscale ||
			     sx >= screen_width - 8 * xscale)) ||
			    ((regs[24] & 0x10) &&
			     /* the vertical border covers a whole character row */
			     (sy < height * yscale ||
			      sy >= screen_height - height * yscale)))
				continue;
			border[x] = 0;
			sx = sx / xscale - (hscroll & 15);
			if (sx < 0) { dest[x] = colour(bg, altpal); continue; }
			col = sx / 8;
			pixel = sx & 7;
			cell = row * (columns + regs[27]) + col;
			if (mode & 5)
				attr = vram[(attrbase + cell -
					attr_row_origin * (columns + regs[27])) & 0xffff];
			if (mode & 2) {
				dataaddr = base + (row - video_row_origin) *
					   (columns * height + regs[27]) +
					   line * columns + col;
				bits = vram[dataaddr & 0xffff];
			} else {
				unsigned int ch = vram[(base + cell -
					video_row_origin * (columns + regs[27])) & 0xffff];
				unsigned int set = charset;
				if ((mode & 5) == 1 || (mode & 5) == 5)
					set ^= attr >> 7;
				dataaddr = ((regs[28] & 0xe0) << 8) + set * 4096 +
					   ch * 16 + line;
				bits = line <= (regs[23] & 31) ?
					vram[dataaddr & 0xffff] : 0;
			}
			mc = (mode & 5) == 5 && ((mode & 2) || (attr & 0x20));
			if ((mode & 5) == 1 || (mode & 5) == 5) {
				fg = attr & 15;
				if (!mc && !(mode & 2)) {
					reverse = (attr & 0x40) != 0;
					if ((mode & 5) == 1 && (attr & 0x20) &&
					    line == (regs[29] & 31)) bits = 0xff;
					if ((attr & 0x10) &&
					    (frame & ((regs[24] & 0x20) ? 32 : 16)))
						bits = 0;
				}
			} else if (mode & 4) {
				fg = attr & 15;
				bg = attr >> 4;
			}
			if ((mode & 7) == 7) { fg = attr & 15; bg = attr >> 4; }
			if (!(mode & 2) && ((base + cell -
			    video_row_origin * (columns + regs[27])) & 0xffff) == address(&regs[14]) &&
			    line >= (regs[10] & 31) && line < (regs[11] & 31) &&
			    (regs[10] & 0x60) != 0x20 &&
			    !((regs[10] & 0x40) &&
			      (frame & ((regs[10] & 0x20) ? 32 : 16))))
				reverse = !reverse;
			if (regs[24] & 0x40) reverse = !reverse;
			if (reverse) bits ^= 0xff;
			if (mc) {
				bit = pixel < (regs[22] & 15) ?
					(bits >> (6 - (pixel & ~1))) & 3 : 0;
				if (bit == 1) bg = regs[33] & 15;
				else if (bit == 2) bg = regs[33] >> 4;
				else if (bit == 3) bg = fg;
				foreground[x] = bit != 0;
				dest[x] = colour(bg, altpal);
			} else {
				bit = pixel < (regs[22] & 15) && (bits & (0x80 >> pixel));
				foreground[x] = bit != 0;
				dest[x] = colour(bit ? fg : bg, altpal);
			}
		}
	}
	if (vram && !(control & 0x80))
		render_sprites(y, dest, foreground, border);
	/* Without interlace, every second rasterline stays dark, including the
	   border and the sprites. */
	if (!(regs[8] & 2) && rline_odd)
		memset(dest, 0, GRAPHLIB_WIDTH);
next_line:
	if (display_started && ++display_phase >= yscale) {
		display_phase = 0;
		if (++display_line >= height) {
			display_line = 0;
			display_row++;
		}
	}
}

/* frame rate of the current video mode: 50 Hz (720x576), or 60 Hz (720x480, r8 bit 6) */
unsigned int viccy2_frame_rate(void) {
	return (regs[8] & 0x40) ? 60 : 50;
}

/*
 * Without interlace (TV mode always counts as interlaced), bit 0 of the raster
 * match value is ignored, and the match is on the odd line of the line pair.
 */
static unsigned int raster_match_line(void) {
	return (regs[8] & 0x22) ? raster_match : raster_match | 1;
}

static void viccy2_rline_cb(alarm_t *alarm, CLOCK current) {
	unsigned int lines = total_lines();
	unsigned int rate = viccy2_frame_rate();
	(void)current;
	current_line = rline;
	if (rline == raster_match_line()) {
		regs[36] |= 1;
		split = 1;
		split_line = rline;
		update_irq();
	}
	render_line(rline);
	if (++rline >= lines) {
		rline = 0;
		frame++;
		split = 0;
		if (text_callback) {
			text_callback(text_cells);
			memset(text_cells, 0x20, sizeof(text_cells));
		}
		if (have_display) {
			unsigned int shown = visible_lines();
			if (shown < GRAPHLIB_HEIGHT)
				memset(pixbuf + shown * GRAPHLIB_WIDTH, 0,
				       (GRAPHLIB_HEIGHT - shown) * GRAPHLIB_WIDTH);
			/* The 65816 core does not provide a way to return from CPU_run. */
			if (graphlib_poll_events())
				exit(EXIT_SUCCESS);
			graphlib_update();
		}
	}
	/* Distribute fractional CPU cycles across scanlines without drift. */
	if (cpld) {
		/* 800 x 524 dots at 25 MHz = 838400 clocks of 50 MHz per frame,
		   in ticks of the 50/48 MHz CPLD bus clock */
		line_fraction += 800 * 524 * 2;
		set_alarm_clock_plus(alarm, line_fraction / (lines * 48));
		line_fraction %= lines * 48;
		return;
	}
	line_fraction += 1000000;
	set_alarm_clock_plus(alarm, line_fraction / (lines * rate));
	line_fraction %= lines * rate;
}

void viccy2_init(alarm_context_t *actx, uchar *memory, int display_available) {
	memset(regs, 0, sizeof(regs));
	memset(alternate, 0, sizeof(alternate));
	memset(sprite_x, 0, sizeof(sprite_x));
	memset(sprite_y, 0, sizeof(sprite_y));
	memset(sprite_ctrl, 0, sizeof(sprite_ctrl));
	memset(sprite_colours, 0, sizeof(sprite_colours));
	memcpy(palette, default_palette, 16);
	memcpy(palette + 16, default_palette, 16);
	slots_per_line = 80; regs[6] = 25; regs[9] = 7;
	regs[10] = 0x20; regs[11] = 8;
	regs[12] = 0x80; regs[14] = 0x80;
	regs[22] = 8; regs[23] = 7; regs[26] = 0xf0;
	regs[32] = 0x90; regs[38] = 9; regs[39] = 80;
	regs[42] = 0x97;
	index_reg = control = charset = 0;
	rline = current_line = frame = line_fraction = raster_match = split_line = 0;
	split = irq_state = 0;
	display_started = display_row = display_line = display_phase = 0;
	rline_odd = 0;
	memset(text_cells, 0x20, sizeof(text_cells));
	if (cpld) cpld_apply();
	vram = memory;
	have_display = display_available;
	pixbuf = display_available ? graphlib_get_framebuffer() : headless_pixels;
	alarm_init(&v2_alarm, "viccy2", actx, &viccy2_rline_cb, 0, NULL);
	set_alarm_clock_diff(&v2_alarm, 1);
}

static uchar *register_ptr(unsigned int n) {
	if (n >= 96) return NULL;
	if (n >= 64) {
		if (regs[63] == 0) return &palette[n - 64];
		if (regs[63] == 4 && (n & 3) == 3) return &sprite_ctrl[(n - 64) / 4];
		if (regs[63] == 6 && n < 72) return &sprite_colours[n - 64];
		return NULL;
	}
	if ((regs[40] & 1) && (n == 12 || n == 13)) return &alternate[n - 12];
	if ((regs[40] & 1) && (n == 20 || n == 21)) return &alternate[n - 18];
	if ((regs[40] & 1) && n == 25) return &alternate[4];
	return &regs[n];
}

/* R1 counts 40 column characters in compatibility or 40 column mode */
static int r1_is_doubled(void) {
	return (regs[32] & 0x80) || !is_80col();
}

static int is_sprite_position(unsigned int n) {
	return n >= 64 && n < 96 && regs[63] == 4 && (n & 3) != 3;
}

/* sprite position registers count double pixels / rasterlines? */
static int sprite_x_shift(int sprite) {
	return (is_80col() || (sprite_ctrl[sprite] & 0x40)) ? 0 : 1;
}

static int sprite_y_shift(int sprite) {
	return ((regs[8] & 3) == 3 || (sprite_ctrl[sprite] & 0x40)) ? 0 : 1;
}

static void write_sprite_position(unsigned int n, uchar value) {
	int sprite = (n - 64) / 4;
	int xs = sprite_x_shift(sprite), ys = sprite_y_shift(sprite);
	unsigned int *x = &sprite_x[sprite], *y = &sprite_y[sprite];
	unsigned int low;

	switch (n & 3) {
	case 0:
		low = 0xff << xs | xs;		/* bit 0 is cleared if doubled */
		*x = (*x & ~low & 0x3ff) | value << xs;
		break;
	case 1:
		low = 0xff << ys | ys;
		*y = (*y & ~low & 0x3ff) | value << ys;
		break;
	case 2:
		low = xs ? 0x200 : 0x300;
		*x = (*x & ~low) | ((unsigned int)value << (8 + xs) & low);
		low = ys ? 0x200 : 0x300;
		*y = (*y & ~low) | ((unsigned int)value << (4 + ys) & low);
		break;
	}
}

static uchar read_sprite_position(unsigned int n) {
	int sprite = (n - 64) / 4;
	unsigned int x = sprite_x[sprite] >> sprite_x_shift(sprite);
	unsigned int y = sprite_y[sprite] >> sprite_y_shift(sprite);

	switch (n & 3) {
	case 0: return x & 0xff;
	case 1: return y & 0xff;
	default: return (x >> 8 & 3) | (y >> 4 & 0x30);
	}
}

static void write_register(unsigned int n, uchar value) {
	uchar *p = register_ptr(n);
	if (is_sprite_position(n)) { write_sprite_position(n, value); return; }
	if (!p) return;
	if (n == 1) {
		slots_per_line = r1_is_doubled() ? (value & 0x3f) * 2 : value & 0x7f;
		return;
	}
	if (n == 30) { raster_match = (raster_match & 0x300) | value; return; }
	if (n == 31) { raster_match = (raster_match & 0xff) | ((value & 3) << 8); return; }
	if (n == 36) { regs[36] &= ~value; update_irq(); return; }
	if (n == 8 && (regs[32] & 0x80)) value = (value & 15) | (*p & 0xf0);
	if ((n == 12 || n == 14) && (regs[32] & 0x80)) value ^= 0x80;
	if (n == 9 && (regs[32] & 0x80)) {
		/* compatibility mode: up to 9 lines per character, and set the
		   vertical position to match the character height */
		regs[39] = (value & 8) ? 60 : 80;
		value = (value & 8) ? 8 : value & 7;
	}
	*p = value;
	if (n == 35) update_irq();
}

static int in_vsync(void) {
	if (cpld) return current_line < 4;
	return (regs[8] & 0x40) ? current_line >= 8 && current_line < 14
				: current_line >= 599 && current_line < 604;
}

static scnt read_register(unsigned int n) {
	uchar *p = register_ptr(n);
	if (is_sprite_position(n)) return read_sprite_position(n);
	if (n == 1) return r1_is_doubled() ? slots_per_line >> 1 : slots_per_line;
	if (n == 30) return current_line & 0xff;
	if (n == 31) return (current_line >> 8) & 3;
	if (n == 36) return regs[36] | ((regs[35] & regs[36] & 15) ? 0x80 : 0);
	if (n == 37) {
		CLOCK now = v2_alarm.context->clk;
		return (v2_alarm.clk > now && v2_alarm.clk - now <= 4 ? 0x40 : 0) |
		       (in_vsync() ? 0x20 : 0);
	}
	if (!p) return 0xff;
	if ((n == 12 || n == 14) && (regs[32] & 0x80)) return *p ^ 0x80;
	return *p;
}

void viccy2_wr(scnt addr, scnt val) {
	unsigned int port = addr & 0x7f;
	if (cpld) {
		/* CRTC: index at even, data at odd addresses; only R9 and R12 */
		if (!(addr & 1)) index_reg = val & 0x1f;
		else if (index_reg == 9) cpld_r9 = val, cpld_apply();
		else if (index_reg == 12) cpld_r12 = val, cpld_apply();
		return;
	}
	if (port == 0 || port == 2) index_reg = val & 0x7f;
	else if (port == 1 || port == 3) {
		write_register(index_reg, val);
		if (port == 3) index_reg = (index_reg + 1) & 0x7f;
	} else if (port < 96 && (regs[32] & 0x40)) write_register(port == 5 ? 1 : port, val);
}

scnt viccy2_peek(scnt addr) {
	unsigned int port = addr & 0x7f;
	if (cpld) return 0xff;		/* the CPLD CRTC registers are write only */
	if (port == 0) return 0x80;
	if (port == 2) return index_reg;
	if (port == 1 || port == 3) return read_register(index_reg);
	if (port < 96 && (regs[32] & 0x40)) return read_register(port == 5 ? 1 : port);
	return 0xff;
}

scnt viccy2_rd(scnt addr) {
	scnt value = viccy2_peek(addr);
	if (cpld) return value;
	if ((addr & 0x7f) == 3) index_reg = (index_reg + 1) & 0x7f;
	return value;
}


