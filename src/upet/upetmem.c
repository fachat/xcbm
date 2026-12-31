
#include	<stdio.h>
#include	<stdlib.h>
#include 	<string.h>
#include 	<errno.h>

#include	"log.h"
#include 	"config.h"
#include	"types.h"
#include	"alarm.h"
#include	"bus.h"
#include	"cpu.h"
#include 	"mem.h"
#include 	"upetmem.h"
#include 	"petio.h"
#include 	"upetvideo.h"
#include 	"mon.h"
#include 	"spi.h"
#include 	"hsg.h"

/*******************************************************************/


static uchar fram[0x80000];	// 512k Fast RAM
static uchar vram[0x80000];	// 512k Video RAM
// extended RAM of the Ultra-CPU 3.0A (-H EXTRAM): the upper bytes of its
// 16 bit wide RAM chips, in CPU banks $20-$27 and $28-$2f
static uchar xfram[0x80000];	// 512k extended Fast RAM
static uchar xvram[0x80000];	// 512k extended Video RAM
static int extram;		// if set, the extended RAM is fitted

/*
 * Physical pages (4k, index into pet_info): 0-127 Fast RAM, 128-255 Video
 * RAM, 256-383 extended Fast RAM, 384-511 extended Video RAM. pet_info has
 * UPETPAGES entries, i.e. these 512 pages repeat for the 4M monitor bank.
 */
#define	PG_FRAM		0
#define	PG_VRAM		128
#define	PG_XFRAM	256
#define	PG_XVRAM	384

static int swap;		// if set, swap FRAM and VRAM
static int bank;		// $e802: which 32k page is mapped into the low 32k of bank 0
static int low32k_fonly;	// if set, only the 16 Fast RAM pages can be mapped (old FPGA)
static int hibank = 0x01;	// $e80b: which 32k page is mapped into the upper 32k of bank 0
static int no_hibank;		// if set, there is no $e80b (old FPGA, CPLD): always page $01
static int vidblk;		// location of the video window in vram
static int wprot;		// write protect bits from $e801
static int vctrl = 0x40;	// video control (as $e807 of the FPGA)
static int cpld;		// if set, emulate the CPLD Micro-PET (-H CPLD)
static int cpld_vctrl;		// CPLD video control $e800 as written

static meminfo_t pet_info[UPETPAGES];

// per-CPU-page copies of pet_info for write protected pages in bank 0.
// Write protection is a property of the CPU address ($9xxx-$fxxx), not of the
// physical RAM page, so the same physical page stays writable when it is
// reached through a different CPU address (e.g. via the low 32k mapping).
static meminfo_t wp_info[16];

// the low 32k mapped to the CS/A bus (or an unused page selection) - there is
// no bus memory in the emulator, so it behaves like an empty bus
static meminfo_t nomem_info = {
	-1, NULL, NULL, NULL, NULL, NULL, NULL
};

/*
 * VRAM address of the $8xxx video window, as in MapperPET.vhd: the window
 * is mapped in 2k blocks starting at the video block from $e805 (wrapping
 * around within $8000-$bfff).
 * With colour RAM ($e807 bit 3 = 0), $8800-$8fff is the colour RAM at $c000
 * + block * 2k; without it, $8800-$8fff is the next character block.
 */
static unsigned int video_block_address(unsigned int block, scnt addr) {
	return 0x8000 + ((block & 7) << 11) + (addr & 0x7ff);
}

static unsigned int video_window_address(scnt addr) {
	unsigned int offset = addr & 0xfff;
	if (cpld) {
		// CPLD: one of four 4k blocks ($e805 bits 1-2), bit 0 swaps the 2k halves
		return 0x8000 + ((vidblk & 6) << 11) +
			(offset ^ ((vidblk & 1) ? 0x800 : 0));
	}
	if (vctrl & 0x08)
		return video_block_address(vidblk + (offset >> 11), addr);
	return video_block_address(vidblk, addr) +
		((offset & 0x800) ? 0x4000 : 0);
}

static scnt video_window_read(meminfo_t *inf, scnt addr) {
	(void)inf;
	return vram[video_window_address(addr)];
}

static void video_window_write(meminfo_t *inf, scnt addr, scnt value) {
	unsigned int offset = addr & 0xfff;
	unsigned int limit = 0x400 << ((vctrl >> 5) & 3);
	(void)inf;
	if (offset >= limit) return;
	vram[video_window_address(addr)] = value;
}

static meminfo_t video_window = {
	0, NULL, NULL, video_window_write, video_window_read,
	video_window_read, NULL
};

static void video_window_page9_write(meminfo_t *inf, scnt addr, scnt value) {
	(void)inf;
	// $9000-$97ff: video block + 2, $9800-$9fff: video block + 3
	vram[video_block_address(vidblk + 2 + ((addr >> 11) & 1), addr)] = value;
}

static meminfo_t video_window_page9 = {
	0, NULL, NULL, video_window_page9_write, NULL, NULL, NULL
};

/*
 * Registers of the HSG card at $af00-$afff ($e801 bit 0 in register bank $fc). They
 * replace the memory there (hsgio in MapperPET.vhd): it is not written to, whatever is mapped
 * to $axxx, and the write protection has no effect on them.
 */
static int hsg;
static meminfo_t *hsg_below;		// what is mapped to the rest of $axxx

static int is_hsg(scnt addr) {
	return (addr & 0x0f00) == 0x0f00;
}

static void hsg_page_write(meminfo_t *inf, scnt addr, scnt value) {
	(void)inf;
	if (is_hsg(addr)) hsg_wr(addr & 0xff, value);
	else if (hsg_below->mt_wr) hsg_below->mt_wr[addr & 0x0fff] = value;
}

static scnt hsg_page_below(scnt addr) {
	return hsg_below->mt_rd ? hsg_below->mt_rd[addr & 0x0fff] : 0xa0 | ((addr >> 8) & 0x0f);
}

static scnt hsg_page_read(meminfo_t *inf, scnt addr) {
	(void)inf;
	return is_hsg(addr) ? hsg_rd(addr & 0xff) : hsg_page_below(addr);
}

static scnt hsg_page_peek(meminfo_t *inf, scnt addr) {
	(void)inf;
	return is_hsg(addr) ? hsg_peek(addr & 0xff) : hsg_page_below(addr);
}

static meminfo_t hsg_page = {
	0, NULL, NULL, hsg_page_write, hsg_page_read, hsg_page_peek, NULL
};

uchar *mem_video_ram(void) {
	return vram;
}

static bank_t rambank = {
	"ram",
	add_mem_trap,
	rm_mem_trap,
	bank_mem_peek,
	bank_mem_poke,
	pet_info,
	UPETPAGESMASK
};

/*
 * which physical page (index into pet_info) is mapped into CPU page i (0-7)
 * of bank 0, as selected by the low 32k bank register $e802.
 *
 * $00-$0f: one of the 16 32k pages of the 512k Fast RAM
 * $10-$1f: one of the 16 32k pages of the 512k Video RAM
 * $20-$3f: the CS/A bus (1M, selected via memsel) - not emulated, empty
 * $40-$4f: with EXTRAM, one of the 16 32k pages of the extended Fast RAM
 * $50-$5f: with EXTRAM, one of the 16 32k pages of the extended Video RAM
 * $40-$ff: otherwise nothing
 *
 * With the LOW32KFONLY hardware option (old FPGA), only the lower four bits
 * are used, and only Fast RAM can be mapped.
 *
 * returns -1 for an unmapped page
 */
/* physical page for 32k page value v ($e802 / $e80b), 4k page i (0-7) */
static int page32k(int v, int i) {
	if (v < 0x10) {
		return PG_FRAM + v * 8 + i;
	}
	if (v < 0x20) {
		return PG_VRAM + (v & 0x0f) * 8 + i;
	}
	if (extram && v >= 0x40 && v < 0x50) {
		return PG_XFRAM + (v & 0x0f) * 8 + i;
	}
	if (extram && v >= 0x50 && v < 0x60) {
		return PG_XVRAM + (v & 0x0f) * 8 + i;
	}
	return -1;
}

static int low32k_page(int i) {
	int lb = low32k_fonly ? (bank & 0x0f) : bank;

	return page32k(lb, i);
}

/*
 * which physical page is mapped into CPU page 8 + i (i = 0-7, $8000-$ffff)
 * of bank 0, as selected by the high 32k bank register $e80b. It uses the
 * same values as $e802 (see MapperPET.vhd):
 *
 * $00-$0f: Fast RAM page; $01 (reset value) is the normal memory there
 * $10-$1f: Video RAM page
 * $20-$3f: the CS/A bus - not enabled in the FPGA either, so nothing
 * $40-$4f: with EXTRAM, extended Fast RAM page
 * $50-$5f: with EXTRAM, extended Video RAM page
 * $40-$ff: otherwise nothing
 *
 * The I/O page, the video window and write protection are put on top of
 * this in setmap(), as in the FPGA.
 *
 * returns -1 for an unmapped page
 */
static int hi32k_page(int i) {
	int hb = no_hibank ? 0x01 : hibank;

	return page32k(hb, i);
}

/* 
 * initialize the CPU memory map, depending on the configuration chosen
 */
void setmap(void) {
	int i;

	int j; //=UPETPAGES/2;
	int k;

	logout(0, "set map (bank=%d, hibank=%d, swap=%d)", bank, hibank, swap);

	for(i=0;i<UPETPAGES;i++) {
		// CPU banks repeat every 1M (as in MapperPET.vhd: RA is bank(3:0)),
		// except for the extended RAM in banks $20-$2f with EXTRAM
		j = i & 255;
		cpumap[i].mask = 0;
		cpumap[i].m_wr = NULL;
		cpumap[i].m_rd = NULL;
		cpumap[i].m_peek = NULL;

		if (extram && (i >> 4) >= 0x20 && (i >> 4) < 0x30) {
			// extended Fast RAM ($20-$27), extended Video RAM ($28-$2f)
			k = PG_XFRAM + j;
		} else if (j < 128) {
			if (swap) {
				k = j + 128;
			} else {
				k = j;
				if (i < 8) {
					k = low32k_page(i);
				} else if (i < 16) {
					k = hi32k_page(i - 8);
				}
			}
		} else {
			if (swap) {
				if ((j-128) < 8) {
					k = ((bank & 0x0f) * 8) + j - 128;
				} else {
					k = j - 128;
				}
			} else {
				k = j;
			}
		}

		//logout(0, "map page %02x to ram bank at %02x", i, k);

		cpumap[i].inf = (k < 0) ? &nomem_info : &pet_info[k];

		// write protect mapping (CPU address based, bank 0 only)
		if (((i == 9) && (wprot & 0x10))
			|| ((i == 10) && (wprot & 0x20))
			|| ((i == 11) && (wprot & 0x40))
			|| ((i >= 12) && (i <= 15) && (wprot & 0x80))
			) {
			wp_info[i] = *cpumap[i].inf;
			wp_info[i].mt_wr = NULL;
			cpumap[i].inf = &wp_info[i];
		}
		
		// video window
		if (i == 8 && !(vctrl & 0x04)) {
			cpumap[i].inf = &video_window;
		}
		if (i == 9 && !(vctrl & 0x04) && (vctrl & 0x60) == 0x60) {
			video_window_page9.mt_rd = cpumap[i].inf->mt_rd;
			cpumap[i].inf = &video_window_page9;
		}
		// registers of the HSG card
		if (i == 10 && hsg) {
			hsg_below = cpumap[i].inf;
			hsg_page.page = hsg_below->page;
			hsg_page.traplist = hsg_below->traplist;
			cpumap[i].inf = &hsg_page;
		}
		// mask/comp flags for I/O area
		if (i == 14) {
			// I/O memory space 
			// note: limited to 4k page
			cpumap[i].mask = 0x0f00;
			cpumap[i].comp = 0x0800;
			cpumap[i].m_wr = &io_wr;
			cpumap[i].m_rd = &io_rd;
			cpumap[i].m_peek = &io_peek;
		}
	}
}

/*
 * video control: $e807 on the FPGA, $e800 on the CPLD. The CPLD only shares
 * bit 2 (0 = $8xxx shows the video window) with the FPGA register; it has no
 * colour RAM, and the window is always 4k, so it is mapped to the FPGA's
 * "no colour RAM, 4k window" setting.
 */
void mem_set_vctrl(byte b) {
	cpld_vctrl = b;
	vctrl = cpld ? ((b & 0x04) | 0x48) : b;
	setmap();
}

void mem_set_cpld(int flag) {
	cpld = flag;
	mem_set_vctrl(cpld ? 0 : 0x40);
}

/*
 * Is an access to the given (CPU, mapped) address a CS/A bus access?
 * These run in sync with the 1 MHz bus clock (see Top.vhd, is_bus):
 * - CPU banks $10-$1f (bus memory, /MEMSEL)
 * - the low 32k of bank 0 when mapped to the bus ($e802 = $20-$3f)
 * - the I/O area $e8xx (/IOSEL, e.g. PIAs and VIAs), except for the
 *   registers inside the FPGA: control registers $e800-$e80b, DAC
 *   $e830-$e83f, and the video controller $e880-$e88f. The I2C master at
 *   $e80c-$e80f has the timing of a bus access, also inside the FPGA.
 *   $e890-$e8df depend on the video controller, see is_bus() in upetemu.c
 */
int mem_is_bus(unsigned int addr) {
	unsigned int bnk = (addr >> 16) & 0xff;
	unsigned int a = addr & 0xffff;

	/* The CPLD Micro-PET has no CS/A bus, and its VIA and PIAs are on the
	   board, clocked with the CPU clock: no access waits for a 1 MHz bus */
	if (cpld) {
		return 0;
	}
	if (bnk >= 0x10 && bnk < 0x20) {
		return 1;
	}
	if (bnk != 0) {
		return 0;
	}
	if (a < 0x8000) {
		return (!low32k_fonly) && bank >= 0x20 && bank < 0x40;
	}
	if ((a & 0xff00) == 0xe800) {
		unsigned int r = a & 0xf0;
		if ((a & 0xfc) == 0x0c) return 1;
		return !(r == 0x00 || r == 0x30 || r == 0x80);
	}
	return 0;
}

void mem_set_bank(byte newbank) {
	bank = low32k_fonly ? (newbank & 0x0f) : newbank;
	setmap();
}

byte mem_get_bank(void) {
	return bank;
}

void mem_set_low32k_fonly(int flag) {
	low32k_fonly = flag ? 1 : 0;
	if (low32k_fonly) {
		bank &= 0x0f;
	}
	setmap();
}

int mem_get_low32k_fonly(void) {
	return low32k_fonly;
}

void mem_set_hibank(byte newbank) {
	hibank = newbank;
	setmap();
}

byte mem_get_hibank(void) {
	return hibank;
}

/* old FPGA and CPLD: there is no $e80b, the upper 32k is always page $01 */
void mem_set_no_hibank(int flag) {
	no_hibank = flag ? 1 : 0;
	if (no_hibank) {
		hibank = 0x01;
	}
	setmap();
}

int mem_has_hibank(void) {
	return !no_hibank;
}

/* map the registers of the HSG card to $af00-$afff */
void mem_set_hsg(int flag) {
	hsg = flag ? 1 : 0;
	setmap();
}

/* -H EXTRAM: the extended RAM of the Ultra-CPU 3.0A is fitted */
void mem_set_extram(int flag) {
	extram = flag ? 1 : 0;
	setmap();
}

int mem_get_extram(void) {
	return extram;
}

/* the extended RAM, for tests: 0 = Fast RAM, 1 = Video RAM */
uchar *mem_ext_ram(int video) {
	return video ? xvram : xfram;
}

void mem_set_map(byte newmap) {
	wprot = newmap & 0xf0;
	swap = 0; //newmap & 0x02;
	setmap();
}

void mem_set_vidblk(byte newblk) {
	vidblk = newblk;
	setmap();
}


/*******************************************************************/
/*
 * initialize the bank information that stays constant
 * and is then used by setmap() to set the actual CPU mapping
 */
void inimemvec(void){
	int i;

	int j;
	uchar *base;

	for (i=0; i < UPETPAGES; i++) {
		j = i & 511;

		if (j < PG_VRAM) {
			base = fram + (j - PG_FRAM) * 4096;	// Fast RAM
		} else if (j < PG_XFRAM) {
			base = vram + (j - PG_VRAM) * 4096;	// media (Video) RAM
		} else if (j < PG_XVRAM) {
			base = xfram + (j - PG_XFRAM) * 4096;	// extended Fast RAM
		} else {
			base = xvram + (j - PG_XVRAM) * 4096;	// extended Video RAM
		}
		pet_info[i].page=i;
		pet_info[i].mt_wr=base;
		pet_info[i].mt_rd=base;
		pet_info[i].traplist=NULL;
		pet_info[i].mf_wr=NULL;
		pet_info[i].mf_rd=NULL;
		pet_info[i].mf_peek=NULL;
	}

	/* the CPU map parts that may need to survive a setmap() */
	for(i=0;i<UPETPAGES;i++) {
		cpumap[i].mask = 0;
		cpumap[i].comp = 0;

		cpumap[i].traplist=NULL;
	}
	setmap();
}

void mem_init() {
	//config_register(mem_pars);

	mon_register_bank(&rambank);

	bank = 0;
	hibank = 0x01;

	vmem_set(vram + 0x8000, 0x0fff);
}

void mem_start() {
	inimemvec();

	mem_set_map(0x02);	// reset state

	//spi_ipl(vram+0xff00);
	spi_ipl(fram+0xff00);

	return;
}

