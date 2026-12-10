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
	puts("upet memory tests passed");
	return 0;
}
