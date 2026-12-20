
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"

#include "ccurses.h"
#include "mem.h"
#include "upetmem.h"
#include "video.h"
#include "viccy2.h"
#include "petio.h"

/***********************************************************************/
/* PET video manipulation routines                                     */
/* Note. we're already implementing the Colour-PET variant             */
/***********************************************************************/

void updatevideo(void);

int crtc_reg[16];
int videopage=0;

static int width=80;
static int scrlen=80*25;

/* video RAM (mirrors 0x8xxx of CPU pet bank 
 * ... or the 64k video dRAM on the CS/A CRTC board 
 * The values are set from the memory module
 */
static uchar *vram;
static scnt vrmask = 0;

/* screen (character memory) offset in VRAM 
 * This is set via CRTC or CS/A video control
 * register in crtc_wr()
 */
static scnt vrbase = 0;

/* current CRTC register (for register read/write) */
static scnt reg = 0;

void vmem_set(uchar *vramp, scnt mask) {
	vram = vramp;
	vrmask = mask;
}

void vset_width(scnt w) {
	width = w;
	scrlen = width * 25;
	updatevideo();
}

void wrvid(scnt a, scnt b){
	static chtype c;
	static int line, col;
	if(a<scrlen) {
		line=a/width;
		col =a%width;
//logout(0, "wrvid(%d,%d)-> %d, update=%d", line, col, b, update);
		c=b&0x7f;
		if(c<32)
			c+=96;
		if(b&0x80)
			c|=A_REVERSE;
		if(color) {
// NOTE: color makes stuff invisible on xcsa running GeckOS 1.3
//		 	c|=COLOR_PAIR(vram[(vrbase+a+0x800)&vrmask]);
		}

		mvaddch(line,col,c);
		if(update)
			refresh();
/*
		move(line,col);
		echochar(c);
*/
	}
}

void updatevideo(void) {
	int i;
	//val=vic_reg[24];
	//screenadr=videopage+1024*(val>>4);
	update=0;
	for(i=0;i<scrlen;i++) {
	  wrvid(i,vram[(vrbase+i)&vrmask]);
	}
	update=1;
/*	touchwin(scr);*/
	refresh();
}

void set_vdrive_cb(struct alarm_s *alarm, CLOCK current);
void clr_vdrive_cb(struct alarm_s *alarm, CLOCK current);

alarm_t set_vdrive = {
	"Set VDRIVE",
	NULL,
	set_vdrive_cb,
	0,
	NULL,
	CLOCK_MAX
};

alarm_t clr_vdrive = {
	"Clear VDRIVE",
	NULL,
	clr_vdrive_cb,
	0,
	NULL,
	CLOCK_MAX
};

/*
 * The PET VSYNC (VDRIVE, to PIA1 CB1) comes from the video controller,
 * so its period follows the video mode: 50 Hz (720x576) or 60 Hz (720x480).
 * The alarms run on the 1 MHz peripheral clock.
 */
/*
 * frame length in cycles of the 1 MHz peripheral clock.
 * frac carries the remainder (in 50 MHz clocks) for the CPLD from one frame
 * to the next; each of the two VDRIVE alarms has its own.
 */
static CLOCK frame_cycles(unsigned int *frac) {
	// 720x576p50: 864 x 625 dots at 27 MHz = 20000 us
	// 720x480p60: 858 x 525 dots at 27 MHz = 16683 us
	// CPLD Micro-PET: 640x480 at 60 Hz with 800 x 524 dots at 25 MHz,
	// i.e. 838400 clocks of 50 MHz. Its "1 MHz" clock is 50 MHz / 48,
	// so a frame is 17466 2/3 of its cycles
	if (viccy2_is_cpld()) {
		CLOCK n;
		*frac += 800 * 524 * 2;
		n = *frac / 48;
		*frac %= 48;
		return n;
	}
	return (viccy2_frame_rate() == 60) ? 16683 : 20000;
}

static unsigned int set_frac, clr_frac;

void set_vdrive_cb(struct alarm_s *alarm, CLOCK current) {
	io_set_vdrive(1);
	set_alarm_clock_plus(&set_vdrive, frame_cycles(&set_frac));
}

void clr_vdrive_cb(struct alarm_s *alarm, CLOCK current) {
	io_set_vdrive(0);
	set_alarm_clock_plus(&clr_vdrive, frame_cycles(&clr_frac));
}


	
static void display_text(const uchar *cells) {
	int r, c;
	for (r = 0; r < VICCY2_TEXT_ROWS; r++) {
		for (c = 0; c < VICCY2_TEXT_COLS; c++) {
			uchar b = cells[r * VICCY2_TEXT_COLS + c];
			chtype ch = b & 0x7f;
			if (ch < 32) ch += 96;
			if (b & 0x80) ch |= A_REVERSE;
			mvaddch(r, c, ch);
		}
	}
	refresh();
}

int video_init(BUS *bus, int cyclesperframe){
	int i;
	update=0;
	for(i=0;i<16;i++) crtc_reg[i]=0;
	//screenadr=0x8000;
//	crtc_wr(33,0);

	// 128 cycles VDRIVE pulse
	set_vdrive.data = cyclesperframe;
	alarm_register(&bus->actx, &set_vdrive);
	set_alarm_clock(&set_vdrive, 0);
	clr_vdrive.data = cyclesperframe;
	alarm_register(&bus->actx, &clr_vdrive);
	set_alarm_clock(&clr_vdrive, 128);

	vset_width(40);

	updatevideo();
	viccy2_set_text_callback(display_text);
	return(0);
}

static inline void colram_wr(scnt adr, scnt val) {
	if(color && adr<1000) {
	  wrvid(adr,vram[(vrbase+adr)&vrmask]);
	}
}

/* 
 * note that vmem_wr is called with a mapped (CPU) address.
 * Therefore we include meminfo_t to understand where in
 * vram physical space we actually are
 */
void vmem_wr(meminfo_t *inf, scnt addr,scnt val ) {
	scnt offset = addr & 0x0fff;

	// calculate physical address
	scnt phys = vrmask & (offset + ((inf->page & 0x0f) << 12));

	logout(2, "vmem_wr(addr=%04x, page=%d, -> offset=%04x, phys=%04x, vrbase=%04x", 
			addr, inf->page, offset, phys, vrbase);

	if (phys < vrbase || phys > vrbase + 2000) {
		return;
	}

	// this should have been done by setbyt() already
	//vram[(phys + offset) & vrmask] = val;

	//if (offset & 0x800) {
		// write col RAM
	//	colram_wr(offset, val);
	//} else {
		wrvid(phys - vrbase, val);
	//}
}


void crtc_wr(scnt xreg,scnt val ) {

	xreg &= 0x0f;
	if (xreg < 8) {
		// CRTC
		xreg &= 1;
		if (xreg == 0) {
			reg = val & 0x1f;
			return;
		}

		logout(0, "CRTC reg %d <- %02x", reg, val);

		// write to actual register
		switch(reg) {
		case 12:
			// display start address high (6 bit)
			vrbase = vrbase & 0xff | ((val & 0x3f) << 8);
			updatevideo();
			break;
		case 13:
			// display start address low (8 bit)
			vrbase = vrbase & 0xff00 | (val & 0xff);
			updatevideo();
			break;
		default:
			break;
		}
	} else {
		// CRTC board control register (TODO: CS/A only)
		// bits 0/1 are vrbase 14/15
		vrbase = vrbase & 0x3fff | ((val & 0x03) << 14);
	}
}

scnt crtc_rd(scnt xreg) {
#if 0
	return(xreg==18?0:vic_reg[xreg]);
#endif
	return 0;
}

