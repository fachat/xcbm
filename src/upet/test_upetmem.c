#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "mem.h"
#include "upetmem.h"

memmap_t cpumap[UPETPAGES];

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
trap_t *add_mem_trap(bank_t *b, saddr a, void (*f)(CPU *, scnt), const char *n) {
	(void)b; (void)a; (void)f; (void)n; return NULL;
}
trap_t *rm_mem_trap(bank_t *b, saddr a) { (void)b; (void)a; return NULL; }
scnt bank_mem_peek(bank_t *b, saddr a) { (void)b; (void)a; return 0; }
void bank_mem_poke(bank_t *b, saddr a, scnt v) { (void)b; (void)a; (void)v; }
void mon_register_bank(bank_t *b) { (void)b; }
void vmem_set(uchar *v, scnt mask) { (void)v; (void)mask; }
void wrvid(scnt a, scnt v) { (void)a; (void)v; }
void spi_ipl(uchar *v) { (void)v; }
void io_wr(scnt a, scnt v) { (void)a; (void)v; }
scnt io_rd(scnt a) { (void)a; return 0; }
scnt io_peek(scnt a) { (void)a; return 0; }
void hsg_wr(scnt a, scnt v) { (void)a; (void)v; }
scnt hsg_rd(scnt a) { (void)a; return 0; }
scnt hsg_peek(scnt a) { (void)a; return 0; }

int main(void) {
	uchar *vram;
	mem_init();
	mem_start();
	vram = mem_video_ram();
	mem_set_vctrl(0x40);
	mem_set_vidblk(2);
	setbyt(0x8000, 0x12);
	setbyt(0x8800, 0x34);
	assert(vram[0x9000] == 0x12 && vram[0xd000] == 0x34);
	assert(getbyt(0x8000) == 0x12 && getbyt(0x8800) == 0x34);
	setbyt(0x89000, 0x56);
	assert(getbyt(0x8000) == 0x56);
	mem_set_vctrl(0x48);
	setbyt(0x8800, 0x78);
	assert(vram[0x9800] == 0x78 && getbyt(0x8800) == 0x78);
	mem_set_vctrl(0);
	setbyt(0x8400, 0x99);
	assert(vram[0x9400] != 0x99);
	mem_set_vctrl(4);
	setbyt(0x8000, 0xab);
	assert(getbyt(0x8000) == 0xab && vram[0x9000] == 0x56);
	mem_set_vctrl(0x40);
	assert(getbyt(0x8000) == 0x56);
	setbyt(0x9000, 0x23);
	mem_set_vctrl(0x68);
	setbyt(0x9000, 0x45);
	assert(getbyt(0x9000) == 0x23 && vram[0xa000] == 0x45);
	/* without colour RAM, the window maps in 2k blocks from the video
	   block, also for odd blocks, and wraps around (MapperPET.vhd) */
	mem_set_vctrl(0x48);
	mem_set_vidblk(3);
	setbyt(0x8000, 0x61);
	setbyt(0x8800, 0x62);
	assert(vram[0x9800] == 0x61 && vram[0xa000] == 0x62);
	assert(getbyt(0x8000) == 0x61 && getbyt(0x8800) == 0x62);
	mem_set_vidblk(7);
	setbyt(0x8000, 0x63);
	setbyt(0x8800, 0x64);
	assert(vram[0xb800] == 0x63 && vram[0x8000] == 0x64);
	/* 8k window: $9xxx writes go to blocks +2 and +3 */
	mem_set_vctrl(0x68);
	mem_set_vidblk(6);
	setbyt(0x9000, 0x65);
	setbyt(0x9800, 0x66);
	assert(vram[0x8000] == 0x65 && vram[0x8800] == 0x66);
	mem_set_vidblk(2);

	/* low 32k mapping via $e802 (CPU address $1xxxx+ is the physical
	   Fast RAM address, $08xxxx+ the physical Video RAM address) */
	mem_set_vctrl(0x40);
	mem_set_map(0x00);
	mem_set_bank(0x03);		/* Fast RAM page 3 */
	assert(mem_get_bank() == 0x03);
	setbyt(0x6f00, 0x11);
	assert(getbyt(0x1ef00) == 0x11);
	mem_set_bank(0x12);		/* Video RAM page 2 */
	assert(mem_get_bank() == 0x12);
	setbyt(0x0100, 0x22);
	assert(vram[0x10100] == 0x22 && getbyt(0x90100) == 0x22);
	assert(getbyt(0x0100) == 0x22);
	mem_set_bank(0x25);		/* CS/A bus: no memory in the emulator */
	setbyt(0x0100, 0x33);
	assert(getbyt(0x0100) == 0x01);	/* open bus */
	assert(vram[0x10100] == 0x22 && getbyt(0x10100) != 0x33);
	mem_set_bank(0x40);		/* nothing selected */
	assert(getbyt(0x1234) == 0x12);
	/* LOW32KFONLY: only 4 bits, Fast RAM only */
	mem_set_low32k_fonly(1);
	assert(mem_get_low32k_fonly() == 1);
	assert(mem_get_bank() == 0x00);
	mem_set_bank(0x12);		/* -> Fast RAM page 2 */
	assert(mem_get_bank() == 0x02);
	setbyt(0x0100, 0x44);
	assert(getbyt(0x10100) == 0x44 && vram[0x10100] == 0x22);
	mem_set_low32k_fonly(0);
	mem_set_bank(0x12);
	assert(getbyt(0x0100) == 0x22);
	/* write protection is by CPU address, not by physical page:
	   Fast RAM page 1 holds CPU $8000-$ffff, and stays writable via $6fxx */
	mem_set_bank(0x01);
	mem_set_map(0x80);		/* write protect $c000-$ffff */
	setbyt(0x6f00, 0x55);
	assert(getbyt(0x6f00) == 0x55 && getbyt(0x0ef00) == 0x55);
	setbyt(0xef00, 0x66);		/* protected via the CPU address */
	assert(getbyt(0x6f00) == 0x55);
	mem_set_map(0x00);
	setbyt(0xef00, 0x66);
	assert(getbyt(0x6f00) == 0x66);
	mem_set_bank(0x00);
	/* -H CPLD: video control at $e800, no colour RAM, always a 4k window
	   in one of four 4k blocks ($e805 bits 1-2), bit 0 swaps the halves */
	mem_set_cpld(1);
	mem_set_vidblk(3);
	mem_set_vctrl(0x00);		/* bit 2 = 0: video window */
	setbyt(0x8000, 0x71);
	setbyt(0x8800, 0x72);
	setbyt(0x8c00, 0x73);		/* no window size limit */
	assert(vram[0x9800] == 0x71 && vram[0x9000] == 0x72 && vram[0x9400] == 0x73);
	assert(getbyt(0x8000) == 0x71 && getbyt(0x8800) == 0x72);
	mem_set_vctrl(0x60);		/* the FPGA's window size bits do nothing */
	setbyt(0x9000, 0x74);
	assert(getbyt(0x9000) == 0x74 && vram[0xa000] != 0x74);
	mem_set_vctrl(0x04);		/* bit 2 = 1: Fast RAM at $8000 */
	setbyt(0x8000, 0x75);
	assert(vram[0x9800] == 0x71 && getbyt(0x8000) == 0x75);
	mem_set_cpld(0);
	mem_set_vidblk(2);

	/* high 32k mapping via $e80b: same values as $e802, reset value $01
	   (the normal memory at $8000-$ffff). CPU $1xxxx is the physical Fast
	   RAM address, $08xxxx+ the physical Video RAM address */
	mem_set_vctrl(0x40);		/* video window at $8000 */
	mem_set_map(0x00);
	assert(mem_get_hibank() == 0x01 && mem_has_hibank());
	setbyt(0xa123, 0x81);
	mem_set_bank(0x01);		/* low 32k = Fast RAM page 1, for checking */
	assert(getbyt(0x2123) == 0x81);
	mem_set_hibank(0x03);		/* Fast RAM page 3: $18000-$1ffff */
	assert(mem_get_hibank() == 0x03);
	setbyt(0xa123, 0x82);
	assert(getbyt(0x1a123) == 0x82);
	assert(getbyt(0x2123) == 0x81);	/* page 1 untouched */
	mem_set_hibank(0x12);		/* Video RAM page 2: $090000-$097fff */
	setbyt(0xc456, 0x83);
	assert(vram[0x14456] == 0x83 && getbyt(0x94456) == 0x83);
	/* the I/O page stays I/O, the rest of $exxx is the mapped page */
	vram[0x16810] = 0x84;
	vram[0x16900] = 0x85;
	assert(getbyt(0xe810) == 0x00);	/* io_rd stub */
	assert(getbyt(0xe900) == 0x85);
	/* the video window at $8000 stays */
	setbyt(0x8000, 0x86);
	assert(vram[0x9000] == 0x86 && vram[0x10000] != 0x86);
	/* write protection by CPU address */
	mem_set_map(0x80);		/* $c000-$ffff */
	setbyt(0xc456, 0x87);
	assert(vram[0x14456] == 0x83);
	mem_set_map(0x00);
	/* CS/A bus, extended RAM (not emulated) and unused values: nothing */
	mem_set_hibank(0x25);
	assert(getbyt(0xa123) == 0xa1);	/* open bus */
	mem_set_hibank(0x41);
	setbyt(0xa123, 0x88);
	assert(getbyt(0xa123) == 0xa1);
	mem_set_hibank(0x01);
	assert(getbyt(0xa123) == 0x81);
	/* old FPGA / CPLD: no $e80b, always page $01 */
	mem_set_hibank(0x03);
	mem_set_no_hibank(1);
	assert(!mem_has_hibank() && mem_get_hibank() == 0x01);
	assert(getbyt(0xa123) == 0x81);
	mem_set_hibank(0x03);		/* ignored for the mapping */
	assert(getbyt(0xa123) == 0x81);
	mem_set_no_hibank(0);
	mem_set_hibank(0x01);
	mem_set_bank(0x00);

	/* without -H EXTRAM, banks $20-$2f mirror banks $00-$0f, and $e802 /
	   $e80b $40-$5f select nothing */
	{
	uchar *xf = mem_ext_ram(0), *xv = mem_ext_ram(1);
	assert(!mem_get_extram());
	setbyt(0x010100, 0x91);
	assert(getbyt(0x210100) == 0x91);
	setbyt(0x290200, 0x92);
	assert(getbyt(0x090200) == 0x92 && vram[0x10200] == 0x92);
	assert(xf[0x10100] != 0x91 && xv[0x10200] != 0x92);
	mem_set_bank(0x41);
	assert(getbyt(0x0100) == 0x01);	/* open bus */
	mem_set_bank(0x00);

	/* -H EXTRAM: banks $20-$27 extended Fast RAM, $28-$2f extended
	   Video RAM; banks $30 and above still mirror the lower banks */
	mem_set_extram(1);
	assert(mem_get_extram());
	setbyt(0x210100, 0xa1);
	assert(xf[0x10100] == 0xa1 && getbyt(0x010100) == 0x91);
	setbyt(0x290200, 0xa2);
	assert(xv[0x10200] == 0xa2 && getbyt(0x090200) == 0x92);
	setbyt(0x27ffff, 0xa3);
	setbyt(0x2fffff, 0xa4);
	assert(xf[0x7ffff] == 0xa3 && xv[0x7ffff] == 0xa4);
	assert(getbyt(0x310100) == 0x91);	/* bank $31 = bank $01 */
	/* low 32k: $40-$4f extended Fast RAM, $50-$5f extended Video RAM */
	mem_set_bank(0x41);		/* $208000-$20ffff */
	setbyt(0x0100, 0xa5);
	assert(xf[0x08100] == 0xa5 && getbyt(0x208100) == 0xa5);
	mem_set_bank(0x52);		/* $290000-$297fff */
	assert(getbyt(0x0200) == 0xa2);
	mem_set_bank(0x00);
	/* high 32k: the same values */
	mem_set_hibank(0x43);		/* $218000-$21ffff */
	setbyt(0xa123, 0xa6);
	assert(xf[0x1a123] == 0xa6 && getbyt(0x21a123) == 0xa6);
	mem_set_hibank(0x5f);		/* $2f8000-$2fffff */
	assert(getbyt(0xffff) == 0xa4);
	assert(getbyt(0xe810) == 0x00);	/* the I/O page stays */
	mem_set_hibank(0x01);
	assert(getbyt(0xa123) == 0x81);
	mem_set_extram(0);
	assert(getbyt(0x210100) == 0x91);
	}

	puts("upet memory tests passed");
	return 0;
}
