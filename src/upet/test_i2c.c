
/*
 * test of the I2C interface: PCA9665, TCA9548A and the HDMI monitor
 *
 * With a file name as parameter, writes the EDID data into that file (e.g. for
 * edid-decode).
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "i2c.h"

#define	ENSIO	0x40
#define	STA	0x20
#define	STO	0x10
#define	SI	0x08
#define	AA	0x80
#define	MODE	0x01

static BUS bus;
static int irq;

char *logout_x(const char *file, int line, int level, char *fmt, ...) {
	(void)file; (void)line; (void)level; (void)fmt; return NULL;
}
void cpu_set_irq(scnt mask, uchar flag) { assert(mask == 0x40); irq = flag; }

/* write control register and wait for SI; returns the status. The time taken is
   in "took" */
static int took;

static int cmd(int con) {
	i2c_wr(3, con);
	assert(!irq && !(i2c_rd(3) & SI));
	for (took = 0; took < 20000; took++) {
		if (irq) {
			assert(i2c_rd(3) & SI);
			return i2c_rd(0);
		}
		advance_clock(&bus.actx, 1);
	}
	return -1;
}

static int start(void) { return cmd(ENSIO | STA); }
static int send(int val) { i2c_wr(1, val); return cmd(ENSIO); }

static void stop(void) {
	i2c_wr(3, ENSIO | STO);
	advance_clock(&bus.actx, 40);
	assert(i2c_rd(3) == ENSIO && i2c_rd(0) == 0xf8 && !irq);
}

static void ind(int reg, int val) { i2c_wr(0, reg); i2c_wr(2, val); }
static int rdind(int reg) { i2c_wr(0, reg); return i2c_rd(2); }

static void set_switch(int val) {
	assert(start() == 0x08);
	assert(send(0xe0) == 0x18);
	assert(send(val) == 0x28);
	stop();
}

static int get_switch(void) {
	assert(start() == 0x08);
	assert(send(0xe1) == 0x40);
	assert(cmd(ENSIO) == 0x58);
	stop();
	return i2c_rd(1);
}

/* status after addressing the monitor */
static int probe(void) {
	int st;
	assert(start() == 0x08);
	st = send(0xa0);
	stop();
	return st;
}

static unsigned char edid[256];

static void read_edid(void) {
	int i;

	assert(start() == 0x08);
	assert(send(0xa0) == 0x18);
	assert(send(0) == 0x28);
	assert(start() == 0x10);	// repeated START
	assert(send(0xa1) == 0x40);
	for (i = 0; i < 256; i++) {
		assert(cmd(ENSIO | (i < 255 ? AA : 0)) == (i < 255 ? 0x50 : 0x58));
		edid[i] = i2c_rd(1);
	}
	stop();
}

static void init(void) {
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "test");
	i2c_init(&bus);
}

int main(int argc, char *argv[]) {
	int i, sum;

	init();		// default is with all of them

	// registers after reset
	assert(i2c_rd(0) == 0xf8 && i2c_rd(3) == 0 && rdind(0) == 1 && rdind(1) == 0xe0);
	assert(rdind(2) == 0x9d && rdind(3) == 0x86 && rdind(4) == 0xff && rdind(6) == 0);
	assert(rdind(5) == 0 && rdind(7) == 0);
	ind(0, 0x54); assert(rdind(0) == 0x54);
	ind(2, 1); assert(rdind(2) == 0x9d);		// minimum for the mode
	// software reset, only with the full sequence
	ind(5, 0xa5); i2c_wr(0, 5); i2c_wr(2, 0x5a); assert(rdind(0) == 0x54);
	ind(5, 0xa5); i2c_wr(2, 0x5a); assert(rdind(0) == 1);

	// the first START waits until the oscillator runs; 100 kHz
	assert(start() == 0x08 && took > 550 && took < 600);
	assert(send(0xe0) == 0x18 && took > 85 && took < 100);
	assert(send(0x55) == 0x28);
	stop();
	assert(get_switch() == 0x55);
	// the start time is not needed again
	assert(start() == 0x08 && took < 20);
	stop();

	// monitor is only visible on bus 3
	for (i = 0; i < 8; i++) {
		set_switch(1 << i);
		assert(probe() == (i == 3 ? 0x18 : 0x20));
	}
	set_switch(0x09);
	assert(probe() == 0x18);
	// new value counts from the STOP on
	assert(start() == 0x08 && send(0xe0) == 0x18 && send(0) == 0x28);
	assert(start() == 0x10 && send(0xa0) == 0x18);
	stop();
	assert(probe() == 0x20);
	// nobody there: read address gives a different status
	assert(start() == 0x08 && send(0xa1) == 0x48);
	stop();

	// reset of the switch
	set_switch(0x08);
	i2c_reset_switch();
	assert(probe() == 0x20 && get_switch() == 0);
	// software reset of the master does not reset the switch
	set_switch(0x08);
	ind(5, 0xa5); i2c_wr(2, 0x5a);
	assert(i2c_rd(3) == 0 && get_switch() == 0x08);

	// EDID byte by byte
	read_edid();
	for (i = sum = 0; i < 128; i++) sum += edid[i];
	assert(!(sum & 255));
	for (sum = 0; i < 256; i++) sum += edid[i];
	assert(!(sum & 255));
	assert(edid[0] == 0 && edid[1] == 0xff && edid[126] == 1 && edid[128] == 2);

	// the same in buffered mode, 68 bytes from $36, without ACK for the last.
	i2c_wr(3, ENSIO | STA | MODE);
	advance_clock(&bus.actx, 40);
	assert(i2c_rd(0) == 0x08);
	ind(0, 2);
	i2c_wr(1, 0xa0); i2c_wr(1, 0x36);
	assert(cmd(ENSIO | MODE) == 0x28 && rdind(0) == 2);
	assert(cmd(ENSIO | STA | MODE) == 0x10);
	ind(0, 0x80 | 68);
	i2c_wr(1, 0xa1);
	assert(cmd(ENSIO | MODE) == 0x58 && rdind(0) == (0x80 | 68));
	for (i = 0; i < 68; i++) {
		assert(i2c_peek(1) == edid[0x36 + i]);
		assert(i2c_rd(1) == edid[0x36 + i]);
	}
	assert(cmd(ENSIO | STA | MODE) == 0x10);
	// invalid byte count, at once
	ind(0, 0);
	i2c_wr(3, ENSIO | MODE);
	assert(irq && i2c_rd(0) == 0xfc);
	ind(0, 69);
	i2c_wr(3, ENSIO | MODE);
	assert(irq && i2c_rd(0) == 0xfc);
	ind(0, 1); i2c_wr(1, 0xa0);
	assert(cmd(ENSIO | MODE) == 0x18);	// goes on after correction
	i2c_wr(3, ENSIO | STO | MODE);
	advance_clock(&bus.actx, 40);
	assert(i2c_rd(0) == 0xf8);

	// EDID is write protected
	assert(start() == 0x08 && send(0xa0) == 0x18 && send(8) == 0x28 && send(1) == 0x30);
	stop();
	assert(start() == 0x08 && send(0xa1) == 0x40 && cmd(ENSIO) == 0x58);
	assert(i2c_rd(1) == edid[8]);		// goes on at the word address
	// STOP and START in one
	i2c_wr(3, ENSIO | STO | STA);
	advance_clock(&bus.actx, 60);
	assert(i2c_rd(0) == 0x08);
	// disable: releases the interrupt
	assert(irq);
	i2c_wr(3, 0);
	assert(!irq);
	assert(i2c_hpd());

	if (argc > 1) {
		FILE *f = fopen(argv[1], "wb");
		assert(f && fwrite(edid, 1, 256, f) == 256 && !fclose(f));
	}

	// no switch: monitor is directly there, and no answer from $70
	i2c_configure(1, 0, 1);
	init();
	assert(start() == 0x08 && send(0xe1) == 0x48);
	stop();
	assert(probe() == 0x18);
	i2c_reset_switch();
	assert(probe() == 0x18);

	// no monitor
	i2c_configure(1, 1, 0);
	init();
	assert(!i2c_hpd());
	set_switch(8);
	assert(probe() == 0x20);
	i2c_wr(3, 0);

	// no I2C
	i2c_configure(0, 1, 1);
	assert(!i2c_is_fitted() && !i2c_hpd());

	puts("I2C tests passed");
	return 0;
}

