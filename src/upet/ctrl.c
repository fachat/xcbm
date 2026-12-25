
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
#include "i2c.h"

/* read-back values */

static byte r0_vid;
static byte r1_memmap;
static byte r2_bank;
static byte r3_speed;
static byte r4_vidblk;

/*
 * CPLD Micro-PET (-H CPLD): the video control register is at $e800 (with a
 * different bit layout), there is no $e804, $e806 or $e807, and $e803 has no
 * bit 7. The register bank select at $e800 of the FPGA does not exist.
 */
static int cpld;

void ctrl_set_cpld(int flag) {
	cpld = flag;
	r0_vid = 0;
	mem_set_cpld(flag);
	viccy2_set_cpld(flag);
	cpu_set_clock_12m5(flag);
}

/*
 * $e800-$e807 are control ports; $e808-$e80a are the SPI interface. $e80b
 * is the high 32k bank register, except on the old FPGA and the CPLD
 * (LOW32KFONLY, CPLD), where it is the unused fourth SPI address.
 */
int ctrl_is_reg(scnt adr) {
	return (adr & 0x08) == 0 || ((adr & 0x0f) == 0x0b && mem_has_hibank());
}

/* write control ports e800-e807, and e80b (high 32k bank) */
void ctrl_wr(scnt adr, scnt val) {

	switch (adr & 0x0f) {
	case 0:
		if (cpld) {
			r0_vid = val;
			mem_set_vctrl(val);
			viccy2_set_control(val);
		}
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
		r3_speed = val & (cpld ? 0x03 : 0x83);
		cpu_set_speed_mode(r3_speed & 0x03);
		cpu_set_hide_bogus(r3_speed & 0x80);
		break;
	case 5:
		r4_vidblk = val & 0x07;
		mem_set_vidblk(r4_vidblk);
		break;
	case 7:
		if (cpld) break;
		r0_vid = val;
		if (i2c_is_fitted()) {
			// bit 4: write 1 to reset the I2C switch, read HDMI hot plug detect
			if (val & 0x10) i2c_reset_switch();
			r0_vid &= ~0x10;
		}
		mem_set_vctrl(r0_vid);
		viccy2_set_control(r0_vid);
		break;
	case 11:
		// high 32k bank: which 32k page is at $8000-$ffff (same values as $e802)
		mem_set_hibank(val);
		break;
	default:
		break;
	}
}


/* read control ports e800-e807, and e80b (high 32k bank) */
scnt ctrl_rd(scnt adr) {

	/* The control registers of the CPLD Micro-PET are write-only. What a
	   read returns is undefined on the real machine; the emulator returns 0,
	   so software that writes back what it read gets 40 columns and the
	   screen window at $8xxx, like the burn-in did on the real machine. */
	if (cpld && (adr & 0x0f) < 8)
		return 0;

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
		return r0_vid | (i2c_hpd() ? 0x10 : 0);
	case 11:
		return mem_get_hibank();
	default:
		return 0;
	}
}


