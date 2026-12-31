
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "ef936x.h"
#include "ef936x_font.h"

/*
 * Drawing engine compatible with the EF9365 / EF9366, see ef936x.h
 *
 * The names and the way it draws are those of fpga/vhdl/EF936x.vhd, so that every dot
 * is the same as on the real machine.
 *
 * Timing: a command draws everything at once when it is written. The registers (X, Y) and the
 * memory therefore already have the final contents, but STATUS shows the engine as busy for the
 * time that the FPGA needs. This is the time without other accesses to the video RAM, i.e.
 * the FPGA is a bit slower while the picture is displayed.
 */

#define	QCLK_PER_US	54
#define	QCLK_PER_SLOT	4	/* RAM access */

/* time between the write to CMD and STATUS bit 2, without drawing */
#define	T_COMMAND	6
#define	T_DRAW		16

#define	VRAM_SIZE	0x80000

/* CTRL1 */
#define	C1_DOWN		0x01	/* pen down */
#define	C1_PEN		0x02	/* pen, not eraser */
#define	C1_CYCLIC	0x08
/* bits 4-6 enable the interrupts, the same bits as in STATUS */

/* CTRL2 */
#define	C2_LINE		0x03
#define	C2_TILT		0x04
#define	C2_VERTICAL	0x08

/* STATUS */
#define	ST_LP_DONE	0x01
#define	ST_VBLANK	0x02
#define	ST_READY	0x04
#define	ST_OUTSIDE	0x08
#define	ST_IRQ_LP	0x10
#define	ST_IRQ_VBLANK	0x20
#define	ST_IRQ_READY	0x40
#define	ST_IRQ		0x80

static uchar *vram, *xvram;
static unsigned long long (*clock_cb)(void);
static void (*irq_cb)(int active);
static alarm_t ready_alarm;

/* registers of the chip */
static uchar ctrl1, ctrl2, csize, deltax, deltay;
static unsigned int xpos, ypos;			/* 12 bit */

/* extensions */
static uchar ext_base, ext_bank, ext_size, ext_pen, ext_ers, ext_mode, ext_bpl, ext_data;
static unsigned int ext_hgt;
/* from the HSG card */
static int hsg_xor, hsg_page;

/* status */
static int busy;
static unsigned long long busy_until;
static int vblank;
static int lp_wait, lp_run;			/* light pen sequence */
static uchar irq_flags;				/* as in STATUS */
static int irq_state;

/* the current command: drawing window */
static unsigned int bpp, bpl, win_w, win_h;	/* bits per pixel; bytes, lines */

/*
 * Time of the current command, in clock cycles. One dot per cycle comes to the memory access.
 * If the previous access is not done yet, it waits, and all dots behind it wait as well,
 * also those that are not drawn.
 */
static unsigned long t_dot;	/* when the current dot is at the memory access */
static unsigned long t_mem;	/* when the last memory access is done */

static void memory_access(int slots) {
	unsigned long start;

	if (t_dot < t_mem)
		start = t_dot = t_mem;
	else	/* idle: with the next RAM slot */
		start = (t_dot / QCLK_PER_SLOT + 1) * QCLK_PER_SLOT;
	t_mem = start + slots * QCLK_PER_SLOT;
}

/* ---------------------------------------------------------------------- */
/* status and interrupts */

static void update_irq(void) {
	int active = irq_flags != 0;

	if (active != irq_state) {
		irq_state = active;
		if (irq_cb) irq_cb(active);
	}
}

/* an interrupt is only set if it is enabled at the time of the event */
static void set_irq(uchar flag) {
	if (ctrl1 & flag) {
		irq_flags |= flag;
		update_irq();
	}
}

static void check_ready(void) {
	if (busy && clock_cb() >= busy_until) {
		busy = 0;
		clr_alarm_clock(&ready_alarm);
		set_irq(ST_IRQ_READY);
	}
}

static void ready_cb(alarm_t *alarm, CLOCK current) {
	(void)current;
	check_ready();
	/* the clock can be behind the alarm by a part of a microsecond */
	if (busy) set_alarm_clock(alarm, alarm->context->clk + 1);
}

void ef936x_clear_irq(void) {
	check_ready();
	irq_flags = 0;
	update_irq();
}

int ef936x_irq(void) {
	return irq_state;
}

void ef936x_set_vblank(int active) {
	active = active ? 1 : 0;
	if (active == vblank) return;
	check_ready();
	vblank = active;
	if (active) {
		set_irq(ST_IRQ_VBLANK);
		/* there is no light pen, so the sequence always ends with the frame */
		if (lp_run) {
			lp_run = 0;
			set_irq(ST_IRQ_LP);
		}
	} else if (lp_wait) {
		lp_wait = 0;
		lp_run = 1;
	}
}

/* ---------------------------------------------------------------------- */
/* memory access */

/* the drawing window, from the registers */
static void set_window(void) {
	bpp = ext_size == 0 ? 1 : ext_size == 1 ? 2 : 4;
	bpl = ext_bpl ? ext_bpl : 256;
	if (ext_mode & 0x02) {
		win_w = bpl;
		win_h = ext_hgt;
	} else {
		win_w = 64;
		win_h = (ext_mode & 0x01) ? 256 : 512;
	}
}

/*
 * Memory for a byte of the window; line is counted from the top. NULL if there is no memory.
 * The FPGA does not write when a bank is selected that does not exist, or behind the end
 */
static uchar *window_byte(unsigned int line, unsigned int xb) {
	unsigned int base = ext_base ^ (hsg_page ? 0x40 : 0);
	unsigned int addr;

	if (ext_bank & (xvram ? 0xf0 : 0xf8)) return NULL;
	addr = (ext_bank << 16) + (base << 8) + line * bpl + xb;
	if (addr < VRAM_SIZE) return vram + addr;
	if (xvram && addr < 2 * VRAM_SIZE) return xvram + (addr - VRAM_SIZE);
	return NULL;
}

/* memory of a pixel, NULL if it is outside of the window */
static uchar *pixel_byte(unsigned int x, unsigned int y) {
	unsigned int xb = x * bpp / 8;

	if ((ctrl1 & C1_CYCLIC) && !(ext_mode & 0x02)) {
		xb &= win_w - 1;
		y &= win_h - 1;
	}
	if (xb >= win_w || y >= win_h) return NULL;
	return window_byte(win_h - 1 - y, xb);
}

/* a byte full of pixels in the colour of the pen or eraser */
static uchar fill_byte(int pen) {
	uchar col = pen ? ext_pen : ext_ers;

	switch (bpp) {
	case 1: return (col & 1) ? 0xff : 0;
	case 2: return (col & 3) * 0x55;
	default: return (col & 15) * 0x11;
	}
}

/* "on" is 0 for a dot that is not drawn, but still needs some time */
static void dot(unsigned int x, unsigned int y, int on) {
	uchar *p, mask, fill;

	t_dot++;
	if (!on || !(ctrl1 & C1_DOWN)) return;
	x &= 0xfff;
	p = pixel_byte(x, y & 0xfff);
	if (!p) return;
	memory_access(2);
	/* the leftmost pixel is in the highest bits */
	mask = (uchar)(0xff00 >> bpp) >> (x * bpp & 7);
	fill = fill_byte(ctrl1 & C1_PEN) & mask;
	if ((ext_mode & 0x10) || hsg_xor)
		*p ^= fill;
	else
		*p = (*p & ~mask) | fill;
}

static void clear(int pen) {
	uchar fill = fill_byte(pen);
	unsigned int line, xb;

	for (line = 0; line < win_h; line++) {
		for (xb = 0; xb < win_w; xb++) {
			uchar *p = window_byte(line, xb);
			t_dot++;
			if (p) {
				*p = fill;
				memory_access(1);
			}
		}
	}
}

static void read_byte(void) {
	uchar *p = pixel_byte(xpos, ypos);

	t_dot++;
	if (p) memory_access(1);
	ext_data = p ? *p : 0;
}

/* ---------------------------------------------------------------------- */
/* commands */

/* line type: continuous; 2 on, 2 off; 4 on, 4 off; 10 on, 2 off, 2 on, 2 off */
static int is_line_dot(unsigned int n) {
	n &= 15;
	switch (ctrl2 & C2_LINE) {
	case 0: return 1;
	case 1: return !(n & 2);
	case 2: return !(n & 4);
	default: return n < 10 || (n >> 1) == 6;
	}
}

/*
 * Bits 2-0 are the direction. Bit 0 = 1: by the signs in bit 1 for X and bit 2 for Y,
 * 0: along an axis, which is X if bits 1 and 2 are the same
 */
static void vector(uchar cmd, unsigned int dx, unsigned int dy) {
	int sx = (cmd & 2) ? -1 : 1, sy = (cmd & 4) ? -1 : 1;
	unsigned int major, minor, err, n;
	int steep;

	if (!(cmd & 1)) {
		if (!(cmd & 2) == !(cmd & 4)) dy = 0;
		else dx = 0;
	}
	steep = dy > dx;
	major = steep ? dy : dx;
	minor = steep ? dx : dy;
	err = major / 2;

	for (n = 0; ; n++) {
		int step;

		dot(xpos, ypos, is_line_dot(n));
		if (n == major) break;		/* X and Y stay on the last dot */
		err += minor;
		step = err >= major;
		if (step) err -= major;
		if (!steep || step) xpos = (xpos + sx) & 0xfff;
		if (steep || step) ypos = (ypos + sy) & 0xfff;
	}
}

/* 5 x 8 pixels, or 4 x 4 for the small block, each repeated as set in CSIZE */
static void character(uchar cmd) {
	unsigned int p = (csize >> 4) ? csize >> 4 : 16;
	unsigned int q = (csize & 15) ? csize & 15 : 16;
	int small = cmd == 0x0b;
	unsigned int cols = small ? 4 : 5, rows = small ? 4 : 8;
	unsigned int advance = (small ? 4 : 6) * p;
	unsigned int cx, cy;

	for (cx = 0; cx < cols * p; cx++) {
		uchar bits = ef936x_font[cmd & 0x7f][cx / p];
		t_dot++;	/* wait for the character ROM */
		for (cy = 0; cy < rows * q; cy++) {
			unsigned int tx = (ctrl2 & C2_TILT) ? cx + cy : cx;
			int on = (bits >> (cy / q)) & 1;
			if (ctrl2 & C2_VERTICAL) dot(xpos - cy, ypos + tx, on);
			else dot(xpos + tx, ypos + cy, on);
		}
	}
	if (ctrl2 & C2_VERTICAL) ypos = (ypos + advance) & 0xfff;
	else xpos = (xpos + advance) & 0xfff;
}

static void command(uchar cmd) {
	unsigned long time;

	t_dot = t_mem = 0;
	set_window();

	if (cmd & 0x80) {
		/* short line */
		vector(cmd, (cmd >> 5) & 3, (cmd >> 3) & 3);
	} else if (cmd >= 0x20) {
		character(cmd);
	} else if (cmd >= 0x18) {
		unsigned int d = deltax > deltay ? deltax : deltay;
		vector(cmd, d, d);
	} else if (cmd >= 0x10) {
		vector(cmd, deltax, deltay);
	} else switch (cmd) {
	case 0x00: ctrl1 |= C1_PEN; break;
	case 0x01: ctrl1 &= ~C1_PEN; break;
	case 0x02: ctrl1 |= C1_DOWN; break;
	case 0x03: ctrl1 &= ~C1_DOWN; break;
	case 0x04: clear(0); break;
	case 0x05: xpos = ypos = 0; break;
	case 0x07:
		ctrl1 = ctrl2 = deltax = deltay = 0;
		csize = 0x11;
		/* fall through */
	case 0x06:
		xpos = ypos = 0;
		clear(0);
		break;
	case 0x08:
	case 0x09:
		lp_wait = 1;
		lp_run = 0;
		break;
	case 0x0a:
	case 0x0b: character(cmd); break;
	case 0x0c: clear(ctrl1 & C1_PEN); break;
	case 0x0d: xpos = 0; break;
	case 0x0e: ypos = 0; break;
	case 0x0f: read_byte(); break;
	}

	time = t_dot > t_mem ? t_dot : t_mem;
	time += time ? T_DRAW : T_COMMAND;

	busy = 1;
	busy_until = clock_cb() + time;
	set_alarm_clock(&ready_alarm, (CLOCK)((busy_until + QCLK_PER_US - 1) / QCLK_PER_US));
}

/* ---------------------------------------------------------------------- */
/* registers */

void ef936x_wr(unsigned int reg, uchar val) {

	check_ready();

	switch (reg & 0x1f) {
	case 0:		/* ignored while the last command is still executed */
		if (!busy) command(val);
		break;
	case 1: ctrl1 = val & 0x7f; break;
	case 2: ctrl2 = val & 0x0f; break;
	case 3: csize = val; break;
	case 5: deltax = val; break;
	case 7: deltay = val; break;
	case 8: xpos = (xpos & 0x0ff) | (val & 0x0f) << 8; break;
	case 9: xpos = (xpos & 0xf00) | val; break;
	case 10: ypos = (ypos & 0x0ff) | (val & 0x0f) << 8; break;
	case 11: ypos = (ypos & 0xf00) | val; break;
	case 16: ext_base = val; break;
	case 17: ext_bank = val; break;
	case 18: ext_size = val & 0x03; break;
	case 19: ext_pen = val & 0x0f; break;
	case 20: ext_ers = val & 0x0f; break;
	case 21: ext_mode = val & 0x13; break;
	case 22: ext_bpl = val; break;
	case 23: ext_hgt = (ext_hgt & 0x300) | val; break;
	case 24: ext_hgt = (ext_hgt & 0x0ff) | (val & 0x03) << 8; break;
	default: break;
	}
}

static uchar status(void) {
	uchar st = irq_flags;

	set_window();
	if (!lp_wait && !lp_run) st |= ST_LP_DONE;
	if (vblank) st |= ST_VBLANK;
	if (!busy) st |= ST_READY;
	if (xpos * bpp / 8 >= win_w || ypos >= win_h) st |= ST_OUTSIDE;
	if (irq_flags) st |= ST_IRQ;
	return st;
}

uchar ef936x_peek(unsigned int reg) {

	check_ready();

	switch (reg & 0x1f) {
	case 0: return status();
	case 1: return ctrl1;
	case 2: return ctrl2;
	case 3: return csize;
	case 5: return deltax;
	case 7: return deltay;
	case 8: return xpos >> 8;
	case 9: return xpos & 0xff;
	case 10: return ypos >> 8;
	case 11: return ypos & 0xff;
	case 4: case 6: case 14: case 15: return 0xff;		/* reserved */
	case 16: return ext_base;
	case 17: return ext_bank;
	case 18: return ext_size;
	case 19: return ext_pen;
	case 20: return ext_ers;
	case 21: return ext_mode;
	case 22: return ext_bpl;
	case 23: return ext_hgt & 0xff;
	case 24: return ext_hgt >> 8;
	case 25: return ext_data;
	default: return 0;	/* also the light pen position */
	}
}

uchar ef936x_rd(unsigned int reg) {
	uchar val = ef936x_peek(reg);

	if ((reg & 0x1f) == 0) ef936x_clear_irq();
	return val;
}

/* ---------------------------------------------------------------------- */

void ef936x_set_mode(int xor, int page) {
	hsg_xor = xor;
	hsg_page = page;
}

uchar ef936x_base(void) { return ext_base; }
uchar ef936x_bank(void) { return ext_bank & 0x0f; }
int ef936x_is_9366(void) { return (ext_mode & 0x03) == 1; }
uchar ef936x_data(void) { return ext_data; }

void ef936x_set_ext_ram(uchar *ram) {
	xvram = ram;
}

void ef936x_init(alarm_context_t *actx, uchar *memory,
		unsigned long long (*clock)(void), void (*irq)(int active)) {
	vram = memory;
	clock_cb = clock;
	irq_cb = irq;

	ctrl1 = ctrl2 = deltax = deltay = 0;
	csize = 0x11;
	xpos = ypos = 0;
	ext_base = ext_bank = ext_size = ext_ers = ext_mode = ext_data = 0;
	ext_pen = 1;
	ext_bpl = 64;
	ext_hgt = 0;
	hsg_xor = hsg_page = 0;
	busy = 0;
	vblank = lp_wait = lp_run = 0;
	irq_flags = 0;
	irq_state = 0;

	alarm_init(&ready_alarm, "ef936x", actx, &ready_cb, 0, NULL);
}
