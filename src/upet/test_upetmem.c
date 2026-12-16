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
trap_t *add_mem_trap(bank_t *b, scnt a, void (*f)(CPU *, scnt), const char *n) {
	(void)b; (void)a; (void)f; (void)n; return NULL;
}
trap_t *rm_mem_trap(bank_t *b, scnt a) { (void)b; (void)a; return NULL; }
scnt bank_mem_peek(bank_t *b, saddr a) { (void)b; (void)a; return 0; }
void bank_mem_poke(bank_t *b, saddr a, scnt v) { (void)b; (void)a; (void)v; }
void mon_register_bank(bank_t *b) { (void)b; }
void vmem_set(uchar *v, scnt mask) { (void)v; (void)mask; }
void wrvid(scnt a, scnt v) { (void)a; (void)v; }
void spi_ipl(uchar *v) { (void)v; }
void io_wr(scnt a, scnt v) { (void)a; (void)v; }
scnt io_rd(scnt a) { (void)a; return 0; }
scnt io_peek(scnt a) { (void)a; return 0; }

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
	puts("upet memory tests passed");
	return 0;
}
