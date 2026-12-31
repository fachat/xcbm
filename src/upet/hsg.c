
#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "mem.h"
#include "upetmem.h"
#include "ef936x.h"
#include "viccy2.h"
#include "hsg.h"

/*
 * Registers of the card, as its ROM (324381-01b) uses them; see hsg_p in Top.vhd:
 *   $af00-$af0f	mode register, write only
 *   $af10-$af1f	bit 0: light pen contact, always 0
 *   $af20-$af3f	byte read by command $0f, inverted. The leftmost pixel is in bit 0
 *   $af70-$af7f	EF9365 / EF9366
 * All others read as 0.
 */
#define	MODE_DRAW_PAGE	0x02	/* page to draw in (512x256 only) */
#define	MODE_XOR	0x04	/* read-modify-write */
#define	MODE_DISPLAY	0x08	/* 1 = graphics, 0 = normal display */
#define	MODE_DISP_PAGE	0x10	/* page to display (512x256 only) */

static int fitted = 1;
static int enabled;
static uchar mode;

/* The version of the card (r85) can change at any time, so this is called before the
   engine is used */
static void update_mode(void) {
	ef936x_set_mode((mode & MODE_XOR) != 0, (mode & MODE_DRAW_PAGE) && ef936x_is_9366());
}

void hsg_set_fitted(int flag) {
	fitted = flag ? 1 : 0;
	if (!fitted) hsg_set_enable(0);
}

int hsg_is_fitted(void) {
	return fitted;
}

void hsg_set_enable(uchar val) {
	viccy2_sync();
	enabled = fitted && (val & 1);
	mode = 0;
	update_mode();
	mem_set_hsg(enabled);
}

int hsg_is_enabled(void) {
	return enabled;
}

void hsg_wr(scnt addr, scnt val) {
	viccy2_sync();
	switch (addr & 0xf0) {
	case 0x00:
		mode = val;
		update_mode();
		break;
	case 0x70:
		update_mode();
		ef936x_wr(addr & 0x0f, val);
		break;
	default:
		break;
	}
}

static scnt read_data(void) {
	uchar data = ~ef936x_data();
	uchar val = 0;
	int i;

	for (i = 0; i < 8; i++) {
		if (data & (0x80 >> i)) val |= 1 << i;
	}
	return val;
}

scnt hsg_peek(scnt addr) {
	viccy2_sync();
	switch (addr & 0xf0) {
	case 0x20:
	case 0x30: return read_data();
	case 0x70: return ef936x_peek(addr & 0x0f);
	default: return 0;
	}
}

scnt hsg_rd(scnt addr) {
	if ((addr & 0xf0) == 0x70) {
		viccy2_sync();
		return ef936x_rd(addr & 0x0f);
	}
	return hsg_peek(addr);
}

int hsg_display(void) {
	return (mode & MODE_DISPLAY) != 0;
}

int hsg_display_is_256(void) {
	return ef936x_is_9366();
}

unsigned int hsg_display_address(void) {
	unsigned int base = ef936x_base();

	if ((mode & MODE_DISP_PAGE) && ef936x_is_9366()) base ^= 0x40;
	return (ef936x_bank() & 7) << 16 | base << 8;
}
