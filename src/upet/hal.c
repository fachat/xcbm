/*
 * HAL PCG-6500 emulation, as the FPGA does it (fpga/vhdl/HalPcg.vhd).
 *
 * User port protocol of the card (latches 74LS75, transparent):
 *
 *   PA7 PA6
 *    1   1   PA0-3 -> data bits 4-7
 *    1   0   PA0-3 -> data bits 0-3
 *    0   1   PA0-3 -> address bits 5-8
 *   PA5 rising edge: write the byte, address bits 0-3 from PA0-3, bit 4 from PA4
 *
 * Address = 8 * (code - $40) + line, code $40-$7f, line 0-7. The byte goes to
 * the copy of the character set in block HAL_BLOCK of the video RAM: the upper
 * (lower/upper case) set at +$1000, 16 bytes per character, and inverted to
 * the reverse character at code + $80.
 */

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "upetmem.h"
#include "viccy2.h"
#include "hsg.h"
#include "hal.h"

static int enabled;
static uchar d_hi, d_lo, a_hi;
static uchar pa5 = 1;

void hal_set_enable(uchar val) {
	viccy2_sync();
	enabled = hsg_is_fitted() && (val & 2);
	viccy2_set_hal(enabled, HAL_BLOCK);
}

int hal_is_enabled(void) {
	return enabled;
}

static void write_byte(unsigned int addr, uchar data) {
	uchar *vram = mem_video_ram();
	unsigned int code = addr >> 3;		/* 0-63: screen code $40-$7f */
	unsigned int a = HAL_BLOCK * 0x2000 + 0x1000 + 0x400 + code * 16 + (addr & 7);

	/* the raster must see the write at the right time */
	viccy2_sync();
	vram[a] = data;
	vram[a + 0x800] = data ^ 0xff;
}

void hal_pa(uchar pa) {
	if (enabled) {
		switch (pa & 0xc0) {
		case 0xc0: d_hi = pa & 0x0f; break;
		case 0x80: d_lo = pa & 0x0f; break;
		case 0x40: a_hi = pa & 0x0f; break;
		default: break;
		}
		if ((pa & 0x20) && !pa5)
			write_byte((a_hi << 5) | (pa & 0x1f), (d_hi << 4) | d_lo);
	}
	pa5 = (pa & 0x20) ? 1 : 0;
}
