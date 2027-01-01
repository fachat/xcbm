#define _DEFAULT_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "pia.h"
#include "via.h"
#include "serial.h"
#include "upetemu.h"
#include "rtc.h"

static unsigned int irqs;
PIA pia1, pia2;
VIA via;
char *logout_x(const char *file, int line, int level, char *fmt, ...) {
	(void)file; (void)line; (void)level; (void)fmt; return NULL;
}
void cpu_set_irq(scnt mask, uchar flag) { if (flag) irqs |= mask; else irqs &= ~mask; }
int piavia_init(BUS *bus) { (void)bus; return 0; }
void piavia_set_pa_hook(void (*hook)(uchar pa)) { (void)hook; }
void hal_pa(uchar pa) { (void)pa; }
void pia_wr(PIA *p, uchar reg, uchar val) { (void)p; (void)reg; (void)val; }
uchar pia_rd(PIA *p, uchar reg) { (void)p; (void)reg; return 0x55; }
void via_wr(VIA *p, scnt reg, uchar val) { (void)p; (void)reg; (void)val; }
uchar via_rd(VIA *p, scnt reg) { (void)p; (void)reg; return 0x66; }
void ctrl_wr(scnt a, scnt v) { (void)a; (void)v; }
scnt ctrl_rd(scnt a) { (void)a; return 0x77; }
/* e800-e807, and e80b with the high 32k bank register */
static int hibank = 1;
int ctrl_is_reg(scnt a) { return (a & 8) == 0 || ((a & 15) == 11 && hibank); }
static int spi_writes;
void spi_wr(scnt a, scnt v) { (void)a; (void)v; spi_writes++; }
scnt spi_rd(scnt a) { (void)a; return 0x88; }
scnt spi_peek(scnt a) { (void)a; return 0x99; }
void viccy2_wr(scnt a, scnt v) { (void)a; (void)v; }
scnt viccy2_rd(scnt a) { (void)a; return 0; }
scnt viccy2_peek(scnt a) { (void)a; return 0; }
void viccy2_set_charset(uchar c) { (void)c; }
static int low32k_fonly = -1;
void mem_set_low32k_fonly(int flag) { low32k_fonly = flag; }
void mem_set_no_hibank(int flag) { (void)flag; }
void mem_set_extram(int flag) { (void)flag; }
static int cpld_mode = -1;
void ctrl_set_cpld(int flag) { cpld_mode = flag; }
void ctrl_set_ident(int h, int v, const char *t) { (void)h; (void)v; (void)t; }
unsigned long long cpu_get_ns(void) { return 0; }
uchar *mem_ext_ram(int video) { (void)video; return NULL; }
void ef936x_set_ext_ram(uchar *ram) { (void)ram; }
static int hsg_fitted = 1;
void hsg_set_fitted(int flag) { hsg_fitted = flag; }
static int fixture_mode = -1;
void piavia_set_fixture(int flag) { fixture_mode = flag; }
void piavia_config_init(void) {}
static int usb_fitted = 1;
void max3421e_set_fitted(int flag) { usb_fitted = flag; }
static int i2c_fitted = 1, i2c_switch = 1, i2c_monitor = 1, i2c_writes;
void i2c_configure(int f, int s, int m) { i2c_fitted = f; i2c_switch = s; i2c_monitor = m; }
void i2c_init(BUS *bus) { (void)bus; }
int i2c_is_fitted(void) { return i2c_fitted; }
void i2c_wr(scnt a, scnt v) { (void)a; (void)v; i2c_writes++; }
scnt i2c_rd(scnt a) { (void)a; return 0xaa; }
scnt i2c_peek(scnt a) { (void)a; return 0xbb; }
void io_wr(scnt, scnt);
scnt io_rd(scnt);
scnt io_peek(scnt);
int io_init(BUS *);

/* referenced by the option and menu tables in upetemu.c, but not used here */
void sdcard_set_path(const char *path) { (void)path; abort(); }
void sdcard_attach(void) { abort(); }
int config_cmd_restart(int arg) { (void)arg; abort(); }
void config_message(const char *format, ...) { (void)format; abort(); }

int main(int argc, char **argv) {
	BUS bus;
	FILE *capture;
	int saved, fd1, fd2;
	char line[128], path1[100], path2[100], c;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "test");
	rtc_init();
	if (argc > 1 && !strcmp(argv[1], "disabled")) {
		assert(upet_hardware_option("UART1,+UART2,-UART1,-UART2") == 0);
		assert(upet_hardware_option("UART1,invalid") != 0);
		assert(upet_hardware_option("-I2C") == 0 && !i2c_fitted);
		assert(io_init(&bus) == 0 && bus.actx.num_alarms == 0);
		io_wr(0xe818, 42);
		assert(io_rd(0xe818) == 0 && io_peek(0xe828) == 0);
		assert(io_rd(0xe810) == 0x55 && io_peek(0xe800) == 0x77);
		/* SPI is only at e808-e80a, I2C at e80c-e80f */
		for (int i = 0xe808; i <= 0xe80f; i++) {
			int spi = i <= 0xe80a;
			int val = spi ? 0x88 : i == 0xe80b ? 0x77 : 0xe8;
			spi_writes = 0;
			io_wr(i, 1);
			assert(spi_writes == spi && io_rd(i) == val);
			assert(io_peek(i) == (spi ? 0x99 : val));
		}
		assert(upet_hardware_option("I2C") == 0);
		assert(i2c_fitted && i2c_switch && i2c_monitor);
		i2c_writes = 0;
		for (int i = 0xe808; i <= 0xe80f; i++) {
			int i2c = i >= 0xe80c;
			spi_writes = i2c_writes = 0;
			io_wr(i, 1);
			assert(i2c_writes == i2c && spi_writes == (i <= 0xe80a));
			assert(!i2c || (io_rd(i) == 0xaa && io_peek(i) == 0xbb));
		}
		assert(upet_hardware_option("CPLD") == 0 && !i2c_fitted);
		assert(!hsg_fitted);
		assert(upet_hardware_option("-CPLD") == 0 && i2c_fitted);
		assert(hsg_fitted);
		assert(upet_hardware_option("-HSG") == 0 && !hsg_fitted);
		assert(upet_hardware_option("HSG") == 0 && hsg_fitted);
		assert(upet_hardware_option("-I2CSWITCH,-HDMI") == 0);
		assert(i2c_fitted && !i2c_switch && !i2c_monitor);
		assert(upet_hardware_option("I2CX") != 0 && i2c_fitted);
		assert(upet_hardware_option("-I2C") == 0 && !i2c_fitted);
		hibank = 0;
		assert(io_rd(0xe80b) == 0x88 && io_rd(0xe80f) == 0xe8);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "one")) {
		assert(upet_hardware_option("UART1,+UART2,-UART1") == 0);
		assert(usb_fitted == 1);
		assert(upet_hardware_option("-USB") == 0 && usb_fitted == 0);
		assert(upet_hardware_option("USB") == 0 && usb_fitted == 1);
		assert(upet_hardware_option("RTC=20240229-2359,-UART1") == 0);
		assert(upet_hardware_option("RTC=20230229-2359") != 0);
		assert(upet_hardware_option("RTC=20250101-0000,invalid") != 0);
		assert(upet_hardware_option("+RTC=20250101-0000") != 0);
		rtc_select(true);
		rtc_handle(0x13);
		rtc_handle(5);
		assert(rtc_handle(0xff) == 0x29);
		rtc_select(false);
		assert(io_init(&bus) == 0 && bus.actx.num_alarms == 1);
		assert(io_rd(0xe81d) == 0 && io_rd(0xe82d) == 0x60);
		return 0;
	}
	assert(upet_hardware_option("UART1,+UART2,-UART1") == 0);
	assert(upet_hardware_option("UART1,invalid") != 0);
	assert(upet_hardware_option("UART1,,UART2") != 0);
	assert(upet_hardware_option("+UART1") == 0);
	assert(low32k_fonly == 0);
	assert(upet_hardware_option("LOW32KFONLY") == 0);
	assert(low32k_fonly == 1);
	assert(upet_hardware_option("UART1,-LOW32KFONLY") == 0);
	assert(low32k_fonly == 0);
	assert(upet_hardware_option("+LOW32KFONLY,UART2") == 0);
	assert(low32k_fonly == 1);
	assert(upet_hardware_option("LOW32KFONLYX") != 0);
	assert(low32k_fonly == 1);
	assert(upet_hardware_option("-LOW32KFONLY") == 0);
	assert(cpld_mode == 0);
	assert(upet_hardware_option("CPLD") == 0);
	assert(cpld_mode == 1 && low32k_fonly == 1);
	assert(upet_hardware_option("-CPLD") == 0);
	assert(cpld_mode == 0 && low32k_fonly == 0);
	assert(fixture_mode == 0);
	assert(upet_hardware_option("VIAPIATESTS") == 0);
	assert(fixture_mode == 1 && cpld_mode == 0);
	assert(upet_hardware_option("-VIAPIATESTS") == 0);
	assert(fixture_mode == 0);
	assert(upet_hardware_option("REALCLK") == 0);
	assert(upet_hardware_option("-REALCLK,UART1") == 0);
	assert(upet_hardware_option("REALCLKX") != 0);
	capture = tmpfile();
	assert(capture);
	saved = dup(STDERR_FILENO);
	assert(saved >= 0 && dup2(fileno(capture), STDERR_FILENO) >= 0);
	assert(io_init(&bus) == 0);
	fflush(stderr);
	assert(dup2(saved, STDERR_FILENO) >= 0);
	close(saved);
	rewind(capture);
	assert(fgets(line, sizeof(line), capture) && sscanf(line, "UART1: %99s", path1) == 1);
	assert(fgets(line, sizeof(line), capture) && sscanf(line, "UART2: %99s", path2) == 1);
	fclose(capture);
	assert(strcmp(path1, path2));
	fd1 = open(path1, O_RDWR | O_NOCTTY | O_NONBLOCK);
	fd2 = open(path2, O_RDWR | O_NOCTTY | O_NONBLOCK);
	assert(fd1 >= 0 && fd2 >= 0);
	io_wr(0xe81b, 3);
	io_wr(0xe82b, 3);
	io_wr(0xe819, 1);
	io_wr(0xe829, 1);
	assert(write(fd1, "A", 1) == 1 && write(fd2, "B", 1) == 1);
	advance_clock(&bus.actx, 100);
	assert((irqs & 0x30) == 0x30);
	assert(io_peek(0xe818) == 'A' && io_peek(0xe818) == 'A');
	assert(io_rd(0xe818) == 'A' && (irqs & 0x30) == 0x20);
	assert(io_rd(0xe828) == 'B' && !(irqs & 0x30));
	io_wr(0xe818, 'X');
	io_wr(0xe828, 'Y');
	advance_clock(&bus.actx, 100);
	assert(read(fd1, &c, 1) == 1 && c == 'X');
	assert(read(fd2, &c, 1) == 1 && c == 'Y');
	close(fd1);
	close(fd2);
	puts("xupet serial integration tests passed");
	return 0;
}
