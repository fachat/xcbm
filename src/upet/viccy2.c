

#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "cpu.h"
#include "graphlib.h"
#include "ef936x.h"
#include "hsg.h"
#include "viccy2.h"

#define VICCY_IRQ_MASK 0x08

static alarm_t v2_alarm;
static alarm_context_t *context;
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
static unsigned int rline, frame, raster_match;
static int irq_state;
static int cpld;		/* see below */

/*
 * Raster state
 *
 * As the FPGA, this does not calculate the character position from the
 * rasterline, but uses the same counters as the VHDL code (VideoVBorder.vhd
 * and VideoColorVGA.vhd). So when a program changes registers while the screen is
 * displayed, the display is the same as on the real machine - e.g. a character
 * row only ends when the row counter is _equal_ to R9.
 * The names are those of the VHDL signals, where possible.
 */
/* VBorder; changed at the start of a rasterline (h_zero) only */
static int v_state;			/* 1 = in the display, i.e. after R39 */
static int v_next;			/* last rasterline before the display */
static unsigned int vh_cnt;		/* character rows */
static int text_done;			/* all rows seen: with low rows, vh_cnt wraps */
static unsigned int rcline_cnt;		/* pixel row in the character */
static int rline_cnt0;			/* second rasterline of a line pair */
static int y_border;			/* vertical border */
static int last_line_of_char, vis_line_of_char;
static int crsr_active, uline_active, cblink_active;
/* video and attribute address: at the start of the line, and at the start
   of the row for the next line */
static unsigned int vid_addr, attr_addr, vid_addr_hold, attr_addr_hold;
/* modes, which may be replaced with the alternate values by a raster match */
static int is_match, is_match_d;	/* raster match in this / the previous line */
static int mode;			/* R32 b0: attribute, b1: bitmap, b2: extended */
static int mode_set, hsync_set;		/* R32 / R25 were written in this line */
static uchar hsync;			/* R25 */
static int pal_alt;

/*
 * Display switch of the HSG card: the bitmap of the drawing engine is displayed, with fixed
 * values instead of those in the registers (the signals e_* in VideoColorVGA.vhd). The
 * registers keep their values. Only changes between two frames.
 */
static int ext_on;

/* rendering of the current line */
static int line_x;			/* pixels that are done */
static int line_ended;			/* end of the display window is reached */
static uchar last_attr;			/* attribute of the last character of a line */
static int not_fetched;			/* characters that were not fetched */
static uchar foreground[GRAPHLIB_WIDTH], border[GRAPHLIB_WIDTH], occupied[GRAPHLIB_WIDTH];

/*
 * Timing, in units of the 54 MHz video clock ("qclk"; 50 MHz for the CPLD).
 * A pixel takes two of them. A rasterline starts with h_zero, which is left of
 * the visible area; the raster match and its interrupt come at this time.
 */
static unsigned long long (*clock_cb)(void);
static unsigned long long line_start;
static unsigned int line_len;
#define	PIXELS_BEFORE	46		/* from h_zero to the first visible pixel */

/*
 * Position of the 720 pixel wide visible area, as measured with a simulation
 * of the FPGA sources. x is the column of the visible area, y the rasterline
 * counter (R30/31), which starts at 0 above the visible area:
 *   display window: x = R38 * 8 - 33,  y = R39 + 1
 *   sprites:        x = xpos - 39 (fine mode: -40),
 *                   y = ypos + 2, where bit 0 of ypos is replaced by the inverted R39 bit 0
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

/* vertical sync, which is also the screen interrupt of the PET */
static unsigned int first_vsync_line(void) {
	if (cpld) return 0;
	return (regs[8] & 0x40) ? 8 : 599;
}

static unsigned int last_vsync_line(void) {
	if (cpld) return 3;
	return (regs[8] & 0x40) ? 13 : 603;
}

static void (*vsync_callback)(int active);

void viccy2_set_vsync_callback(void (*cb)(int active)) {
	vsync_callback = cb;
}

void viccy2_set_clock(unsigned long long (*cb)(void)) {
	clock_cb = cb;
}

/* number of rasterlines counted before the first visible one */
static unsigned int first_visible_line(void) {
	return (regs[8] & 0x40) ? 44 : 18;
}

static int is_80col(void) {
	return ext_on || (regs[8] & 0x80) || (control & 2);
}

/*
 * Registers that define the geometry of the display. With ext_on: 512 x 512 or 512 x 256
 * pixels, centered. At 60 Hz, about 16 lines at the top and at the bottom are not visible.
 */
static unsigned int geometry(int n) {
	if (!ext_on) return regs[n];
	switch (n) {
	case 6: return hsg_display_is_256() ? 32 : 64;
	case 9: return 7;
	case 22: return 8;
	case 38: return 17;
	case 39: return (regs[8] & 0x40) ? 28 : 49;
	case 24: return regs[24] & 0x20;	/* only the blink rate */
	default: return 0;
	}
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

static void run_video(void);

void viccy2_set_control(uchar value) {
	run_video();
	if (cpld) {
		cpld_ctrl = value;
		cpld_apply();
		return;
	}
	control = value;
}
void viccy2_set_charset(uchar value) {
	run_video();
	charset = value & 1;
}

static int hal_on, hal_block;

void viccy2_set_hal(int on, int block) {
	run_video();
	hal_on = on;
	hal_block = block & 7;
}

static unsigned int address(const uchar *p) {
	return (p[0] << 8) | p[1];
}

/* r36: bits 0-3 are latched here, bit 4 is the interrupt output of the drawing engine */
static uchar irq_status(void) {
	return (regs[36] & 0x0f) | (ef936x_irq() ? 0x10 : 0);
}

static void update_irq(void) {
	int active = (regs[35] & irq_status()) != 0;
	if (active != irq_state) {
		irq_state = active;
		cpu_set_irq(VICCY_IRQ_MASK, active);
	}
}

static uchar colour(unsigned int number, int alt) {
	return palette[(number & 15) + (alt ? 16 : 0)];
}

/* pixels from - to-1 of the line */
static void render_sprites(unsigned int y, uchar *dest, int from, int to) {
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
		y0 = ((sprite_y[sprite] & ~1u) | (~geometry(39) & 1)) + 2;
		if (flags & 2) xs *= 2;
		if (flags & 4) ys *= 2;
		row = ((int)y - y0) / ys;
		if ((int)y < y0 || row >= 21) continue;
		pointer = vram[((regs[42] << 8) | (0xf8 + sprite)) & 0xffff];
		data = ((regs[42] & 0xc0) << 8) | (pointer << 6);
		for (x = 0; x < 24 * xs; x++) {
			int screenx = x0 + x, bit = x / xs;
			unsigned int bits, value, col;
			if (screenx < from || screenx >= to) continue;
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

static int is_interlace(void) {
	return cpld || ext_on || (regs[8] & 0x22);	/* also with TV timing */
}

static int is_double(void) {
	/* with TV timing, the real machine only has half of the rasterlines,
	   which is shown as doubled lines here */
	return (ext_on ? !hsg_display_is_256() : regs[8] & 1) && !(regs[8] & 0x20);
}

/* number of characters per line */
static int num_columns(void) {
	return ext_on ? 64 : is_80col() ? slots_per_line : slots_per_line >> 1;
}

/* is this rasterline displayed (and fetched) at all? Without interlace, every
   second one stays dark, including the border and the sprites */
static int is_line_fetched(void) {
	return is_interlace() || !rline_cnt0;
}

static void capture_text_row(void) {
	int n = num_columns();
	int i;
	if (n > VICCY2_TEXT_COLS) n = VICCY2_TEXT_COLS;
	for (i = 0; i < n; i++)
		text_cells[vh_cnt * VICCY2_TEXT_COLS + i] = vram[(vid_addr + i) & 0xffff];
}

/*
 * The modes in use: at the start of the screen, or when written, those of the
 * register. In the line after a raster match, the alternate ones if enabled in R40.
 */
static void update_modes(void) {
	if (ext_on)
		mode = 2;
	else if (rline == 0 || mode_set)
		mode = regs[32] & 7;
	else if (is_match_d && (regs[40] & 0x20))
		mode = ((regs[40] >> 2) & 1) | (regs[40] & 2) | ((regs[40] >> 1) & 4);

	if (ext_on)
		hsync = 0;
	else if (rline == 0 || hsync_set)
		hsync = regs[25];
	else if (is_match_d && (regs[41] & 0x40))
		hsync = alternate[4];

	if (rline == 0)
		pal_alt = 0;
	else if (is_match && (regs[40] & 0x10))
		pal_alt = 1;
}

/*
 * Without interlace (TV mode always counts as interlaced), bit 0 of the raster
 * match value is ignored, and the match is on the odd line of the line pair.
 */
static unsigned int raster_match_line(void) {
	return is_interlace() ? raster_match : raster_match | 1;
}

/* rising edge of h_zero in VideoVBorder.vhd */
static void advance_rows(void) {
	int next_row = rline_cnt0 || is_double();

	if (rline == 0) {
		vh_cnt = 0;
		v_state = 0;
		return;
	}
	rline_cnt0 = !rline_cnt0;
	if (!v_state) {
		if (v_next) {
			vh_cnt = 0;
			rcline_cnt = geometry(24) & 15;
			rline_cnt0 = 0;
			v_state = 1;
		}
		return;
	}
	if (is_match && (regs[41] & 0x80) && !ext_on)
		rcline_cnt = regs[41] & 15;
	else if (last_line_of_char)
		rcline_cnt = 0;
	else if (next_row)
		rcline_cnt = (rcline_cnt + 1) & 15;
	if (last_line_of_char)
		vh_cnt = (vh_cnt + 1) & 0xff;
}

/* falling edge of h_zero in VideoVBorder.vhd and VideoColorVGA.vhd */
static void check_rows(void) {
	unsigned int vpos = cpld ? regs[39] - 1 : geometry(39);
	unsigned int v_shift = geometry(24) & 15;
	unsigned int first = (geometry(24) & 0x10) ? 1 : 0;
	int is_first = !rline_cnt0 || is_double();
	int is_last = rline_cnt0 || is_double();

	v_next = !v_state && rline == vpos;
	last_line_of_char = 0;
	if (rline == 0) y_border = 1;
	if (v_state) {
		last_line_of_char = rcline_cnt == (geometry(9) & 15) && is_last;
		if (!cpld && rcline_cnt == (regs[23] & 15) && is_first) vis_line_of_char = 0;
		if (rcline_cnt == 0) vis_line_of_char = 1;
		if (rcline_cnt == v_shift && vh_cnt == first) y_border = 0;
		if (rcline_cnt == v_shift && is_first &&
		    vh_cnt == ((geometry(6) - first) & 0xff)) y_border = 1;
	}

	if (rcline_cnt == (regs[10] & 31)) {
		switch (regs[10] & 0x60) {
		case 0x00: crsr_active = 1; break;
		case 0x20: crsr_active = 0; break;
		case 0x40: crsr_active = (frame & 16) != 0; break;
		case 0x60: crsr_active = (frame & 32) != 0; break;
		}
	} else if (rcline_cnt == (regs[11] & 31)) {
		crsr_active = 0;
	}
	uline_active = rcline_cnt == (regs[29] & 31);
	cblink_active = (frame & ((regs[24] & 0x20) ? 32 : 16)) != 0;
}

/* the addresses are not taken over in the last rasterline of a row */
static int is_new_line(int bitmap) {
	return (rline_cnt0 || is_double()) && (last_line_of_char || bitmap);
}

static void start_line(void) {
	int was_first = v_next;
	int was_last = last_line_of_char;

	if (rline == 0) ext_on = !cpld && hsg_display();

	advance_rows();

	is_match_d = is_match;
	is_match = !cpld && rline == raster_match_line();
	mode_set = hsync_set = 0;
	if (is_match) {
		regs[36] |= 1;
		update_irq();
	}

	check_rows();
	update_modes();
	ef936x_set_vblank(y_border);

	if (!is_new_line(mode & 2) || is_interlace()) vid_addr = vid_addr_hold;
	if (!is_new_line(0) || is_interlace()) attr_addr = attr_addr_hold;

	line_x = 0;
	line_ended = not_fetched = 0;
	memset(foreground, 0, sizeof(foreground));
	memset(border, 1, sizeof(border));
	memset(occupied, 0, sizeof(occupied));

	if (rline == 0) text_done = 0;
	if (text_callback && vram && v_state && !text_done && (was_first || was_last) &&
	    !(mode & 2) && vh_cnt < regs[6] && vh_cnt < VICCY2_TEXT_ROWS)
		capture_text_row();
	if (v_state && vh_cnt >= regs[6]) text_done = 1;
}

/* end of the display window in a line: set the addresses for the next line */
static void end_window(void) {
	if (line_ended) return;
	line_ended = 1;
	if ((mode & 5) && vram && !(control & 0x80) && is_line_fetched() && num_columns())
		last_attr = vram[(attr_addr + num_columns() - 1 - not_fetched) & 0xffff];
	vid_addr += num_columns() - not_fetched;
	attr_addr += num_columns() - not_fetched;
	if (v_next) {
		vid_addr_hold = ext_on ? hsg_display_address() & 0xffff : address(&regs[12]);
		attr_addr_hold = address(&regs[20]);
		return;
	}
	if (is_new_line(0)) attr_addr_hold = attr_addr + regs[27];
	if (is_new_line(mode & 2)) vid_addr_hold = vid_addr + geometry(27);
	/* alternate values on raster match */
	if (is_match && (regs[40] & 0x80) && !ext_on) vid_addr_hold = address(&alternate[0]);
	if (is_match && (regs[40] & 0x40)) attr_addr_hold = address(&alternate[2]);
}

/*
 * multicolour (2-bit) pixels: in text mode enabled per character with attribute
 * bit 5, in bitmap mode always (there, attribute bits 4-7 are the background colour)
 */
static int is_multicolour(uchar attr) {
	return (mode & 5) == 5 && ((mode & 2) || (attr & 0x20));
}

/* bit pattern of a character cell (or 8 pixels of the bitmap), and its attribute */
static unsigned int fetch_cell(int col, uchar *attrp) {
	unsigned int addr = (vid_addr + col - not_fetched) & 0xffff;
	unsigned int bits;
	int cursor = 0, reverse, underline = 0;
	uchar attr = 0;

	/* no reverse or cursor. Only here, the bitmap can be in another bank */
	if (ext_on) {
		*attrp = 0;
		return vram[(hsg_display_address() & 0x70000) | addr];
	}
	if (mode & 5) attr = vram[(attr_addr + col - not_fetched) & 0xffff];
	if (mode & 2) {
		bits = vram[addr];
	} else {
		bits = vis_line_of_char ? vram[((hal_on ? hal_block << 13 : (regs[28] & 0xe0) << 8) +
			(charset ^ ((mode & 1) & (attr >> 7))) * 4096 + vram[addr] * 16 + rcline_cnt) & 0xffff] : 0;
		cursor = crsr_active && addr == address(&regs[14]);
	}
	reverse = cursor ^ ((regs[24] >> 6) & 1);
	/* reverse, blink and underline attributes. Multicolour characters have none */
	if ((mode & 1) && !is_multicolour(attr))
		reverse ^= ((attr >> 6) & 1) ^ (((attr >> 4) & 1) & cblink_active);
	if ((mode & 5) == 1 && (attr & 0x20)) underline = uline_active;

	*attrp = attr;
	return underline ? 0xff : reverse ? bits ^ 0xff : bits;
}

/* colour of a pixel, depending on the mode. Sets *fgp if it is no background */
static uchar pixel_colour(unsigned int bits, uchar attr, int pixel, uchar *fgp) {
	int width = geometry(22) & 15;
	int bit;

	if (is_multicolour(attr)) {
		/* the number of pixels per character applies to the
		   single bits, except for the first bit pair */
		if (width < 8 && !(width && pixel < 2)) bits &= 0xff00 >> width;
		bit = (bits >> (6 - (pixel & 6))) & 3;
		*fgp = bit != 0;
		switch (bit) {
		case 0: return (mode & 2) ? attr >> 4 : regs[26] & 15;
		case 1: return regs[33] & 15;
		case 2: return regs[33] >> 4;
		default: return attr & 15;
		}
	}
	bit = pixel < width && (bits & (0x80 >> pixel));
	*fgp = bit;
	if ((mode & 5) == 4) return bit ? attr & 15 : attr >> 4;
	if (mode & 1) return bit ? attr & 15 : regs[26] & 15;
	return bit ? regs[26] >> 4 : regs[26] & 15;
}

/* render the current line up to pixel "to" (exclusive), with the current registers */
static void render(int to) {
	int xscale = is_80col() ? 1 : 2;
	int left = cpld ? 40 : (geometry(38) & 0x7f) * 8 + WINDOW_X;
	int width = num_columns() * 8 * xscale;
	/* the border extension (R25 b4) covers one character on each side */
	int ext = (hsync & 0x10) ? 8 * xscale : 0;
	/* with 40 columns, the first shift step is only one half of a pixel */
	int shift = (hsync & 7) * xscale - ((hsync & 7) && xscale == 2);
	int from = line_x;
	/* Lines outside the visible area only advance the counters. */
	int screeny = cpld ? (int)((rline + 8) % 480) : (int)rline - (int)first_visible_line();
	int visible = screeny >= 0 && screeny < (int)visible_lines();
	uchar *dest = visible ? pixbuf + screeny * GRAPHLIB_WIDTH : NULL;
	int x, cell = -1;
	unsigned int bits = 0;
	uchar attr = 0;

	if (to > GRAPHLIB_WIDTH) to = GRAPHLIB_WIDTH;
	if (to > from) {
		line_x = to;
		if ((control & 0x80) || !is_line_fetched()) {
			/* the address counters only count what is fetched */
			for (x = from; x < to; x++) {
				int sx = x - left;
				if (sx >= 0 && sx < width && sx % (8 * xscale) == 0)
					not_fetched++;
			}
		}
		if (visible && !is_line_fetched()) {
			memset(dest + from, 0, to - from);
		} else if (visible) {
			int display = vram && (ext_on || (regs[32] & 0x10)) && !(control & 0x80) && !y_border;
			memset(dest + from, colour(regs[34], pal_alt), to - from);
			for (x = from; display && x < to; x++) {
				int sx = x - left;
				if (sx < ext || sx >= width - ext) continue;
				border[x] = 0;
				sx -= shift;
				if (sx < 0) {
					/* the shift register is filled up with ones */
					dest[x] = colour((mode & 5) ? last_attr : regs[26] >> 4, pal_alt);
					foreground[x] = 1;
					continue;
				}
				sx /= xscale;
				if (cell != sx / 8) {
					cell = sx / 8;
					bits = fetch_cell(cell, &attr);
				}
				dest[x] = colour(pixel_colour(bits, attr, sx & 7, &foreground[x]), pal_alt);
			}
			if (vram && !(control & 0x80))
				render_sprites(rline, dest, from, to);
		}
	}
	if (to >= left + width || to >= GRAPHLIB_WIDTH) end_window();
}

/* frame rate of the current video mode: 50 Hz (720x576), or 60 Hz (720x480, r8 bit 6) */
unsigned int viccy2_frame_rate(void) {
	return (regs[8] & 0x40) ? 60 : 50;
}

static void set_line_length(void) {
	if (cpld) {
		/* 800 x 524 dots at 25 MHz = 838400 clocks of 50 MHz per frame */
		line_len = 838400 * (rline + 1) / 480 - 838400 * rline / 480;
	} else {
		/* 858 or 864 pixels at 27 MHz */
		line_len = ((regs[8] & 0x40) ? 858 : 864) * 2;
	}
}

/* The window shows the visible lines of the current mode: 576 with 50 Hz, 480 with 60 Hz */
static void adjust_height(void) {
	int height = cpld ? GRAPHLIB_HEIGHT_60HZ : (int)visible_lines();

	if (height != graphlib_get_height()) graphlib_set_height(height);
}

static void end_frame(void) {
	if (text_callback) {
		text_callback(text_cells);
		memset(text_cells, 0x20, sizeof(text_cells));
	}
	if (have_display) {
		unsigned int shown = visible_lines();
		if (shown < GRAPHLIB_HEIGHT)
			memset(pixbuf + shown * GRAPHLIB_WIDTH, 0,
			       (GRAPHLIB_HEIGHT - shown) * GRAPHLIB_WIDTH);
		adjust_height();
		/* The 65816 core does not provide a way to return from CPU_run. */
		if (graphlib_poll_events())
			exit(EXIT_SUCCESS);
		graphlib_update();
	}
}

static unsigned int clocks_per_us(void) {
	return cpld ? 48 : 54;		/* the "1 MHz" of the CPLD is 50 MHz / 48 */
}

/* current time. The alarms only have a resolution of 1 us, i.e. 27 pixels */
static unsigned long long video_clock(void) {
	return clock_cb ? clock_cb() : (unsigned long long)context->clk * clocks_per_us();
}

/* the interrupt output of the drawing engine has changed */
static void ef936x_irq_cb(int active) {
	(void)active;
	update_irq();
}

/*
 * Bring the display up to the current time. This is called at the start of
 * each line, and before any register changes, so that a change is visible from this
 * position on.
 */
static void run_video(void) {
	unsigned long long now;

	if (!context) return;		/* not initialized yet */
	now = video_clock();

	while (now >= line_start + line_len) {
		render(GRAPHLIB_WIDTH);
		line_start += line_len;
		if (++rline >= total_lines()) {
			rline = 0;
			frame++;
			end_frame();
		}
		set_line_length();
		start_line();
		/* not in start_line(), which is also used before the I/O is set up */
		if (vsync_callback) {
			if (rline == first_vsync_line()) vsync_callback(1);
			if (rline == last_vsync_line() + 1) vsync_callback(0);
		}
	}
	if (now > line_start)
		render((int)((now - line_start) / 2) - PIXELS_BEFORE);
}

void viccy2_sync(void) {
	run_video();
}

static void viccy2_rline_cb(alarm_t *alarm, CLOCK current) {
	unsigned long long next;
	(void)current;
	run_video();
	next = (line_start + line_len + clocks_per_us() - 1) / clocks_per_us();
	set_alarm_clock(alarm, next > context->clk ? (CLOCK)next : context->clk + 1);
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
	regs[12] = cpld ? 0x80 : 0x90; regs[14] = 0x80; regs[20] = 0xd0;
	alternate[0] = 0x90; alternate[2] = 0xd0;
	regs[22] = 8; regs[23] = 15; regs[26] = 0xf0;
	regs[32] = 0x90; regs[38] = 9; regs[39] = 80;
	regs[42] = 0x97;
	index_reg = control = charset = 0;
	rline = frame = raster_match = 0;
	irq_state = 0;
	v_state = v_next = vh_cnt = rcline_cnt = rline_cnt0 = 0;
	y_border = 1;
	last_line_of_char = vis_line_of_char = 0;
	crsr_active = 0;
	vid_addr = attr_addr = vid_addr_hold = attr_addr_hold = 0;
	is_match = is_match_d = 0;
	last_attr = 0;
	text_done = 0;
	ext_on = 0;
	memset(text_cells, 0x20, sizeof(text_cells));
	if (cpld) cpld_apply();
	context = actx;
	vram = memory;
	have_display = display_available;
	pixbuf = display_available ? graphlib_get_framebuffer() : headless_pixels;
	ef936x_init(actx, memory, video_clock, ef936x_irq_cb);
	alarm_init(&v2_alarm, "viccy2", actx, &viccy2_rline_cb, 0, NULL);
	/* the first rasterline starts now */
	line_start = video_clock();
	set_line_length();
	start_line();
	set_alarm_clock(&v2_alarm, (line_start + line_len + clocks_per_us() - 1) / clocks_per_us());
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
	return ((ext_on ? !hsg_display_is_256() : (regs[8] & 3) == 3) || (sprite_ctrl[sprite] & 0x40)) ? 0 : 1;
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

/* r64-r95 with r63 = 255: drawing engine */
static int is_engine(unsigned int n) {
	return n >= 64 && n < 96 && regs[63] == 0xff;
}

static void write_register(unsigned int n, uchar value) {
	uchar *p = register_ptr(n);
	if (is_engine(n)) { ef936x_wr(n - 64, value); return; }
	if (is_sprite_position(n)) { write_sprite_position(n, value); return; }
	if (!p) return;
	if (n == 1) {
		slots_per_line = r1_is_doubled() ? (value & 0x3f) * 2 : value & 0x7f;
		return;
	}
	if (n == 30) { raster_match = (raster_match & 0x300) | value; return; }
	if (n == 31) { raster_match = (raster_match & 0xff) | ((value & 3) << 8); return; }
	if (n == 36) {
		regs[36] &= ~value;
		if ((value & 0x10) && hsg_is_fitted()) ef936x_clear_irq();
		update_irq();
		return;
	}
	/* register windows that do not exist cannot be selected */
	if (n == 63 && value != 0 && value != 4 && value != 6 &&
	    !(value == 0xff && hsg_is_fitted())) return;
	if (n == 35) value &= hsg_is_fitted() ? 0x1f : 0x0f;
	if (n == 8 && (regs[32] & 0x80)) value = (value & 15) | (*p & 0xf0);
	if ((n == 12 || n == 14) && (regs[32] & 0x80)) value ^= 0x80;
	if (n == 9 && (regs[32] & 0x80)) {
		/* compatibility mode: up to 9 lines per character, and set the
		   vertical position to match the character height */
		regs[39] = (value & 8) ? 60 : 80;
		value = (value & 8) ? 8 : value & 7;
	}
	*p = value;
	if (n == 32) mode_set = 1;
	if (n == 25) hsync_set = 1;
	update_modes();
	if (n == 35) update_irq();
}

/*
 * position in the line for the status registers. The next line is counted from
 * the start of the horizontal sync on, i.e. before h_zero
 */
static int line_position(void) {
	return (int)((video_clock() - line_start) / 2);
}

static unsigned int counted_line(void) {
	int hsync_start = (regs[8] & 0x40) ? 778 : 774;
	unsigned int n = line_position() >= hsync_start ? rline + 1 : rline;
	return n >= total_lines() ? 0 : n;
}

static int in_hsync(void) {
	int x = line_position();
	return (regs[8] & 0x40) ? x >= 778 && x < 840 : x >= 774 && x < 838;
}

static int in_vsync(void) {
	return rline >= first_vsync_line() && rline <= last_vsync_line();
}

static scnt read_register(unsigned int n) {
	uchar *p = register_ptr(n);
	if (is_engine(n)) return ef936x_peek(n - 64);
	if (is_sprite_position(n)) return read_sprite_position(n);
	if (n == 1) return r1_is_doubled() ? slots_per_line >> 1 : slots_per_line;
	if (n == 30) return counted_line() & 0xff;
	if (n == 31) return (counted_line() >> 8) & 3;
	if (n == 36) return irq_status() | ((regs[35] & irq_status()) ? 0x80 : 0);
	/* b6 is 1 outside of the horizontal sync */
	if (n == 37) return (in_hsync() ? 0 : 0x40) | (in_vsync() ? 0x20 : 0);
	/* the modes read back as they are in use */
	if (n == 32) return ext_on ? regs[32] : (regs[32] & ~7) | mode;
	if (n == 40) return regs[40] & ~0x10;
	if (!p) return 0xff;
	if ((n == 12 || n == 14) && (regs[32] & 0x80)) return *p ^ 0x80;
	return *p;
}

int viccy2_is_selected(unsigned int addr) {
	addr &= 0xff;
	return addr >= 0x80 && addr < ((!cpld && (regs[32] & 0x40)) ? 0xe0 : 0x90);
}

void viccy2_wr(scnt addr, scnt val) {
	unsigned int port = addr & 0x7f;
	/* what is displayed until now uses the old register values */
	run_video();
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
	run_video();
	if (cpld) return 0xff;		/* the CPLD CRTC registers are write only */
	if (port == 0) return 0x80;
	if (port == 2) return index_reg;
	if (port == 1 || port == 3) return read_register(index_reg);
	if (port < 96 && (regs[32] & 0x40)) return read_register(port == 5 ? 1 : port);
	return 0xff;
}

/* register number that is accessed at this port, or -1 */
static int selected_register(unsigned int port) {
	if (port == 1 || port == 3) return index_reg;
	return port >= 4 && port < 96 && (regs[32] & 0x40) ? (int)port : -1;
}

scnt viccy2_rd(scnt addr) {
	scnt value = viccy2_peek(addr);
	if (cpld) return value;
	/* reading STATUS clears the interrupts of the drawing engine */
	if (selected_register(addr & 0x7f) == 64 && is_engine(64)) ef936x_clear_irq();
	if ((addr & 0x7f) == 3) index_reg = (index_reg + 1) & 0x7f;
	return value;
}


