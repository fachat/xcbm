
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

/*******************************************************************/


static uchar fram[0x80000];	// 512k Fast RAM
static uchar vram[0x80000];	// 512k Video RAM

static int swap;		// if set, swap FRAM and VRAM
static int bank;		// where in fram is the low 32k mapped from?
static int vidblk;		// location of the video window in vram
static int wprot;		// write protect bits from $e801
static int vctrl;		// video control

static meminfo_t pet_info[UPETPAGES];

static unsigned int video_window_address(scnt addr) {
	unsigned int offset = addr & 0xfff;
	if (vctrl & 0x08)
		return 0x8000 + ((vidblk & 6) << 11) + offset;
	return 0x8000 + (vidblk << 11) + (offset & 0x7ff) +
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
	if (offset < 0x800) wrvid(offset, value);
}

static meminfo_t video_window = {
	0, NULL, NULL, video_window_write, video_window_read,
	video_window_read, NULL
};

static void video_window_page9_write(meminfo_t *inf, scnt addr, scnt value) {
	(void)inf;
	vram[(0x9000 + ((vidblk & 6) << 11) + (addr & 0xfff)) & 0xffff] = value;
}

static meminfo_t video_window_page9 = {
	0, NULL, NULL, video_window_page9_write, NULL, NULL, NULL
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
 * initialize the CPU memory map, depending on the configuration chosen
 */
void setmap(void) {
	int i;

	int j; //=UPETPAGES/2;
	int k;

	logout(0, "set map (bank=%d, swap=%d)", bank, swap);

	for(i=0;i<UPETPAGES;i++) {
		j = i & 255;
		cpumap[i].mask = 0;
		cpumap[i].m_wr = NULL;
		cpumap[i].m_rd = NULL;
		cpumap[i].m_peek = NULL;

		if (j < 128) {
			if (swap) {
				k = i + 128;
			} else {
				if (i < 8) {
					k = (bank * 8) + i;
				} else {
					k = i;
				}
			}
		} else {
			if (swap) {
				if ((i-128) < 8) {
					k = (bank * 8) + i - 128;
				} else {
					k = i - 128;
				}
			} else {
				k = i;
			}
		}

		//logout(0, "map page %02x to ram bank at %02x", i, k);

		cpumap[i].inf = &pet_info[k];

		// write protect mapping
		// TODO: check if when swapped FRAM or VRAM is write-protected...
		if (((i == 9) && (wprot & 0x10))
			|| ((i == 10) && (wprot & 0x20))
			|| ((i == 11) && (wprot & 0x40))
			|| ((i >= 12) && (i <= 15) && (wprot & 0x80))
			) {
			cpumap[i].inf->mt_wr = NULL;
		} else {
			cpumap[i].inf->mt_wr = cpumap[i].inf->mt_rd;
		}
		
		// video window
		if (i == 8 && !(vctrl & 0x04)) {
			cpumap[i].inf = &video_window;
		}
		if (i == 9 && !(vctrl & 0x04) && (vctrl & 0x60) == 0x60) {
			video_window_page9.mt_rd = cpumap[i].inf->mt_rd;
			cpumap[i].inf = &video_window_page9;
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

void mem_set_vctrl(byte b) {
	vctrl = b;
	setmap();
}

void mem_set_bank(byte newbank) {
	bank = newbank & 0x0f;
	setmap();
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

	int j; // = UPETPAGES/2;

	for (i=0; i < UPETPAGES; i++) {
		j = i & 255;

		if (j < 128) {
			// fast RAM
			pet_info[i].page=i;
			pet_info[i].mt_wr=fram+j*4096;
			pet_info[i].mt_rd=fram+j*4096;
			pet_info[i].traplist=NULL;
			pet_info[i].mf_wr=NULL;
			pet_info[i].mf_rd=NULL;
			pet_info[i].mf_peek=NULL;
		} else {
			// media RAM
			pet_info[i].page=i;
			pet_info[i].mt_wr=vram+(j-128)*4096;
			pet_info[i].mt_rd=vram+(j-128)*4096;
			pet_info[i].traplist=NULL;
			pet_info[i].mf_wr=NULL;
			pet_info[i].mf_rd=NULL;
			pet_info[i].mf_peek=NULL;
		}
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

	vmem_set(vram + 0x8000, 0x0fff);
}

void mem_start() {
	inimemvec();

	mem_set_map(0x02);	// reset state

	//spi_ipl(vram+0xff00);
	spi_ipl(fram+0xff00);

	return;
}

