
#include "types.h"

#include "ctrl.h"
#include "upetmem.h"

// TODO: all the following due to meminfo_t in upetvideo.h. Needs optimization
#include <stdio.h>
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "emu65816.h"
#include "mem.h"
#include "upetvideo.h"
#include "viccy2.h"

/* read-back values */

static byte r0_vid;
static byte r1_memmap;
static byte r2_bank;
static byte r3_speed;
static byte r4_vidblk;

/* write control ports e800-e807 */
void ctrl_wr(scnt adr, scnt val) {

	switch (adr & 0x0f) {
	case 0:
		break;
	case 1:
		r1_memmap = val & 0xfb;
		mem_set_map(r1_memmap);
		// bit 0: lock the CPU into bank 0 in emulation mode
		cpu_set_force_bank0(val & 0x01);
		break;
	case 2:
		// low 32k bank: 8 bit, unless LOW32KFONLY restricts it to 4 bit
		mem_set_bank(val);
		r2_bank = mem_get_bank();
		break;
	case 3:
		// bits 0-1: speed, bit 7: hide bogus cycles in slow modes
		r3_speed = val & 0x83;
		cpu_set_speed_mode(r3_speed & 0x03);
		cpu_set_hide_bogus(r3_speed & 0x80);
		break;
	case 5:
		r4_vidblk = val & 0x07;
		mem_set_vidblk(r4_vidblk);
		break;
	case 7:
		r0_vid = val;
		mem_set_vctrl(r0_vid);
		viccy2_set_control(r0_vid);
		break;
	default:
		break;
	}
}


/* read control ports e800-e807 */
scnt ctrl_rd(scnt adr) {

	switch (adr & 0x0f) {
	case 0:
		return 0xff;
	case 1:
		return r1_memmap;
	case 2:
		return r2_bank;
	case 3:
		return r3_speed;
	case 5:
		return r4_vidblk;
	case 7:
		return r0_vid;
	default:
		return 0;
	}
}


