/*
 * Tests of the MAX3421E and the USB devices on the SPI register level.
 *
 * usage: test_usb kbd|mouse|hub|out|int|none|host
 * "host" needs the fake libusb from test_libusb.c in LD_LIBRARY_PATH
 */
#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "config.h"
#include "max3421e.h"
#include "usbdev.h"

char *logout_x(const char *f, int l, int c, char *fmt, ...) { (void)f; (void)l; (void)c; (void)fmt; return NULL; }
void config_register(config_t *c) { assert(c[0].sname == 'U'); }

static alarm_context_t ctx;
static int irq;
static void set_irq(int active) { irq = active; }

#define	JMASK	0xc0
enum { RCVFIFO = 1, SNDFIFO = 2, SUDFIFO = 4, RCVBC = 6, SNDBC = 7, USBIRQ = 13, USBCTL = 15,
	CPUCTL = 16, PINCTL = 17, REVISION = 18, HIRQ = 25, HIEN, MODE, PERADDR, HCTL, HXFR, HRSL };

static void tick(int us) { while (us--) advance_clock(&ctx, 1); }

static void wr(int reg, int val) {
	max3421e_select(1);
	max3421e_handle(reg << 3 | 2);
	max3421e_handle(val);
	max3421e_select(0);
	tick(4);
}
static int rd(int reg) {
	int v;
	max3421e_select(1);
	max3421e_handle(reg << 3);
	v = max3421e_handle(0);
	max3421e_select(0);
	tick(4);
	return v;
}
static void wait_irq(int mask, int max_us) {
	CLOCK end = ctx.clk + max_us;
	while (!(rd(HIRQ) & mask)) assert(ctx.clk < end);
}
static int xfer(int hxfr) {
	wr(HIRQ, 0x80);
	wr(HXFR, hxfr);
	while (!(rd(HIRQ) & 0x80)) {
		assert((rd(HRSL) & 0x0f) == 1 || (rd(HIRQ) & 0x80));
	}
	return rd(HRSL) & 0x0f;
}
static int fetch(uint8_t *data) {
	int i, n;
	assert(rd(HIRQ) & 0x04);
	n = rd(RCVBC);
	max3421e_select(1);
	max3421e_handle(RCVFIFO << 3);
	for (i = 0; i < n; i++) data[i] = max3421e_handle(0);
	max3421e_select(0);
	wr(HIRQ, 0x04);
	assert(!(rd(HIRQ) & 0x04));
	return n;
}
static void setup(int type, int req, int value, int index, int len) {
	int i;
	uint8_t s[8] = { type, req, value, value >> 8, index, index >> 8, len, len >> 8 };
	max3421e_select(1);
	max3421e_handle(SUDFIFO << 3 | 2);
	for (i = 0; i < 8; i++) max3421e_handle(s[i]);
	max3421e_select(0);
	assert(xfer(0x10) == 0);
}
/* repeat while the device is busy with a request */
static int xfer_nak(int hxfr) {
	int rv, n = 0;
	while ((rv = xfer(hxfr)) == 4) assert(n++ < 100);
	return rv;
}
static int control_out(int type, int req, int value, int index) {
	setup(type, req, value, index, 0);
	return xfer_nak(0x80);
}
static int control_in(int type, int req, int value, int index, int len, uint8_t *data) {
	int n = 0, k, rv;
	setup(type, req, value, index, len);
	wr(HCTL, 0x20);			/* DATA1 */
	do {
		if ((rv = xfer_nak(0x00))) return -rv;
		k = fetch(data + n);
		n += k;
	} while (k == 8 && n < len);
	assert(xfer(0xa0) == 0);
	return n;
}

/* start the chip up to the reset device, as usb65 does */
static void start(int speed) {
	assert(rd(USBIRQ) == 0);	/* half duplex: nothing to see */
	wr(PINCTL, 0x18);
	assert(rd(REVISION) == 0x13);
	wr(USBCTL, 0x20);
	tick(10);
	assert(!(rd(USBIRQ) & 1));
	wr(USBCTL, 0);
	tick(2000);
	assert(rd(USBIRQ) & 1);
	wr(MODE, 0xc1);
	tick(10);
	wr(HCTL, 4);
	if (speed < 0) {
		assert((rd(HRSL) & JMASK) == 0);
		assert(!(rd(HIRQ) & 0x20));
		return;
	}
	assert(rd(HIRQ) & 0x20);
	/* LOWSPEED=0: J for a full speed, K for a low speed device */
	assert((rd(HRSL) & JMASK) == (speed == USB_LOW ? 0x40 : 0x80));
	/* no answer without a reset */
	wr(MODE, speed == USB_LOW ? 0xc3 : 0xc1);
	wr(HCTL, 4);
	assert((rd(HRSL) & JMASK) == 0x80);
	assert(xfer(0x10) == 14);
	wr(HCTL, 1);
	assert(rd(HCTL) & 1);
	tick(40000);
	assert(rd(HCTL) & 1);
	tick(11000);
	assert(!(rd(HCTL) & 1));
	wr(HIRQ, 0x40);
	wr(MODE, speed == USB_LOW ? 0xcb : 0xc9);
	assert(!(rd(HIRQ) & 0x40));
	wait_irq(0x40, 1100);
	/* the wrong speed does not work */
	wr(MODE, speed == USB_LOW ? 0xc9 : 0xcb);
	assert(xfer(0x10) == 14);
	wr(MODE, speed == USB_LOW ? 0xcb : 0xc9);
}

static void enumerate(int addr) {
	uint8_t d[256];
	int n;
	wr(PERADDR, 0);
	assert(control_out(0, 5, addr, 0) == 0);
	assert(xfer(0x10) == 14);	/* no longer address 0 */
	wr(PERADDR, addr);
	assert(control_in(0x80, 6, 0x100, 0, 0xf0, d) == 18 && d[1] == 1);
	assert(control_in(0x80, 6, 0x100, 0, 8, d) == 8);
	n = control_in(0x80, 6, 0x200, 0, 0xf0, d);
	assert(n == (d[2] | d[3] << 8) && d[1] == 2);
	assert(xfer(0x01) == 14);		/* not configured */
	assert(control_out(0, 9, 1, 0) == 0);
}

static void expect_report(int n, const uint8_t *r) {
	uint8_t d[64];
	assert(xfer(0x01) == 0);
	assert(fetch(d) == n);
	if (memcmp(d, r, n)) {
		printf("report %02x %02x %02x %02x\n", d[0], d[1], d[2], d[3]);
		abort();
	}
}

static void test_kbd(void) {
	uint8_t d[256];
	start(USB_LOW);
	enumerate(5);
	assert(control_in(0x80, 6, 0x300, 0, 0xf0, d) == 4 && d[2] == 9);
	assert(control_in(0x80, 6, 0x301, 0, 0xf0, d) == 12 && d[2] == 'x');
	assert(control_in(0x80, 6, 0x309, 0, 0xf0, d) == -5);	/* stall */
	assert(control_in(0x81, 6, 0x2200, 0, 0xf0, d) == 64 && d[0] == 5);
	assert(control_out(0x21, 11, 0, 0) == 0);
	assert(control_in(0xa1, 3, 0, 0, 1, d) == 1 && d[0] == 0);
	assert(control_out(0x21, 10, 0, 0) == 0);
	wr(HCTL, 0x10);
	assert(xfer(0x01) == 4);		/* NAK */

	/* press and release between two polls: nothing is lost */
	usbhid_key(225, 1);
	usbhid_key(4, 1);
	usbhid_key(5, 1);
	usbhid_key(4, 0);
	usbhid_release_all();
	expect_report(8, (uint8_t[8]){ 2 });
	expect_report(8, (uint8_t[8]){ 2, 0, 4 });
	expect_report(8, (uint8_t[8]){ 2, 0, 4, 5 });
	expect_report(8, (uint8_t[8]){ 2, 0, 5 });
	expect_report(8, (uint8_t[8]){ 0 });
	assert(xfer(0x01) == 4);

	/* wrong toggle: acknowledged, but no data, and RCVTOGRD unchanged */
	usbhid_key(4, 1);
	usbhid_key(4, 0);
	wr(HCTL, (rd(HRSL) & 0x10) ? 0x10 : 0x20);
	{
		int tog = rd(HRSL) & 0x10;
		assert(xfer(0x01) == 6);
		assert(!(rd(HIRQ) & 4) && (rd(HRSL) & 0x10) == tog);
	}
	expect_report(8, (uint8_t[8]){ 0 });	/* back in sync */

	/* unplug, plug in again */
	wr(HIRQ, 0x20);
	assert(!(rd(HIRQ) & 0x20));
	usb_set_plugged(0);
	assert(rd(HIRQ) & 0x20);
	assert((rd(HRSL) & JMASK) == 0);
	assert(xfer(0x01) == 14);
	wr(HIRQ, 0x20);
	usb_set_plugged(1);
	assert(rd(HIRQ) & 0x20);
	assert(xfer(0x01) == 14);		/* needs a new reset */
}

static void test_mouse(void) {
	start(USB_LOW);
	enumerate(1);
	wr(HCTL, 0x10);
	usbhid_mouse_move(100, -100, 0);
	usbhid_mouse_move(100, -100, 1);
	usbhid_mouse_buttons(1);
	usbhid_mouse_buttons(0);
	usbhid_mouse_move(3, 4, 0);
	expect_report(4, (uint8_t[4]){ 0, 127, 129, 1 });
	expect_report(4, (uint8_t[4]){ 0, 73, 183, 0 });
	expect_report(4, (uint8_t[4]){ 1, 0, 0, 0 });
	expect_report(4, (uint8_t[4]){ 0, 3, 4, 0 });
	assert(xfer(0x01) == 4);
	assert(control_out(0x21, 11, 0, 0) == 0);	/* boot protocol */
	usbhid_mouse_move(1, 2, 3);
	{
		uint8_t d[64];
		wr(HCTL, 0x10);
		assert(xfer(0x01) == 0 && fetch(d) == 3 && d[1] == 1 && d[2] == 2);
	}
}

static int port_status(int port) {
	uint8_t d[8];
	assert(control_in(0xa3, 0, 0, port, 4, d) == 4);
	return d[0] | d[1] << 8 | d[2] << 16;
}

static void test_hub(void) {
	uint8_t d[256];
	int port;
	start(USB_FULL);
	enumerate(1);
	assert(control_in(0xa0, 6, 0x2900, 0, 0xf0, d) == 9 && d[2] == 4);
	assert(port_status(1) == 0);
	for (port = 1; port <= 4; port++) assert(control_out(0x23, 3, 8, port) == 0);
	wr(HCTL, 0x10);
	assert(xfer(0x01) == 0 && fetch(d) == 1 && d[0] == 0x06);
	assert(control_in(0xa3, 0, 0, 5, 4, d) == -5);
	assert(port_status(3) == 0x100);
	for (port = 1; port <= 2; port++) {
		assert(port_status(port) == 0x10301);
		control_out(0x23, 1, 16, port);
		assert(port_status(port) == 0x0301);
		/* a port is only enabled by a reset */
		assert(control_out(0x23, 3, 1, port) == 5);
		assert(port_status(port) == 0x0301);
		control_out(0x23, 3, 4, port);
		assert(port_status(port) == 0x0311);
		tick(11000);
		assert(port_status(port) == 0x100303);
		control_out(0x23, 1, 20, port);
		/* low speed device behind a full speed hub: LOWSPEED and HUBPRE needed */
		wr(PERADDR, 0);
		assert(xfer(0x10) == 14);
		wr(MODE, 0xcd);
		assert(xfer(0x10) == 14);
		wr(MODE, 0xcf);
		enumerate(port + 1);
		wr(MODE, 0xc9);
		wr(PERADDR, 1);
	}
	wr(HCTL, 0x20);
	assert(xfer(0x01) == 4);
	wr(MODE, 0xcf);
	wr(PERADDR, 2);
	usbhid_key(20, 1);
	wr(HCTL, 0x10);
	expect_report(8, (uint8_t[8]){ 0, 0, 20 });
	wr(PERADDR, 3);
	usbhid_mouse_move(5, 6, 0);
	wr(HCTL, 0x10);
	expect_report(4, (uint8_t[4]){ 0, 5, 6 });
	/* disabled port: no answer */
	wr(MODE, 0xc9);
	wr(PERADDR, 1);
	control_out(0x23, 1, 1, 2);
	wr(MODE, 0xcf);
	wr(PERADDR, 3);
	assert(xfer(0x01) == 14);
}

/* OUT data with the double buffered FIFO */
static void test_out(void) {
	start(USB_LOW);
	enumerate(1);
	setup(0x21, 9, 0x200, 0, 1);
	wr(HCTL, 0x80);
	wr(SNDFIFO, 0x05);
	wr(SNDBC, 1);
	assert(rd(HIRQ) & 8);		/* 2nd buffer is free */
	wr(SNDFIFO, 0x06);
	wr(SNDBC, 1);
	assert(!(rd(HIRQ) & 8));
	assert(xfer(0x20) == 0);
	assert(rd(HIRQ) & 8);
	assert(!(rd(HRSL) & 0x20));	/* toggle has changed */
	assert(xfer_nak(0x80) == 0);
	/* the 2nd one was not used: take it back, and send it */
	wr(SNDBC, 0);
	wr(SNDFIFO, 0x07);
	wr(SNDBC, 1);
	setup(0x21, 9, 0x200, 0, 1);
	wr(HCTL, 0x80);
	assert(xfer(0x20) == 0 && xfer_nak(0x80) == 0);
	/* bad endpoint, too much data stage */
	assert(xfer(0x25) == 5);
	assert(xfer(0x40) == 2);
}

static void test_int(void) {
	start(USB_LOW);
	assert(!irq);
	wr(HIRQ, 0xff);
	wr(HIEN, 0x40);
	wr(CPUCTL, 1);
	assert(!irq);
	tick(1100);			/* only the alarm, without access */
	assert(irq);
	wr(HIRQ, 0x40);
	assert(!irq);
	tick(1100);
	assert(irq);
	wr(HIEN, 0);
	assert(!irq);
}

static void test_none(void) {
	/* fitted, but nothing in the port */
	start(-1);
	/* not fitted: always 0, so the driver does not see an "oscillator ok" */
	max3421e_set_fitted(0);
	assert(rd(USBIRQ) == 0 && rd(REVISION) == 0);
}

static void test_host(void) {
	void *so = dlopen("libusb-1.0.so.0", RTLD_NOW);
	int *claimed = dlsym(so, "fake_claimed"), *open = dlsym(so, "fake_open");
	int *gone = dlsym(so, "fake_gone"), *reports = dlsym(so, "fake_set_reports");
	uint8_t *led = dlsym(so, "fake_led"), d[256];
	void (*report)(const uint8_t *);
	const uint8_t r[8] = { 2, 0, 30 };
	*(void **)&report = dlsym(so, "fake_report");
	assert(*claimed == 3 && *open == 1);
	start(USB_LOW);
	enumerate(1);
	assert(control_in(0x80, 6, 0x200, 0, 0xf0, d) == 59 && d[4] == 2);
	assert(control_in(0x80, 6, 0x301, 0, 0xf0, d) == -5);
	wr(HCTL, 0x10);
	assert(xfer(0x01) == 4);
	report(r);
	tick(100000);			/* fetched in the background */
	expect_report(8, r);
	assert(xfer(0x01) == 4);
	/* LEDs */
	setup(0x21, 9, 0x200, 0, 1);
	wr(HCTL, 0x80);
	wr(SNDFIFO, 0x02);
	wr(SNDBC, 1);
	assert(xfer(0x20) == 0 && xfer_nak(0x80) == 0);
	assert(*led == 2 && *reports == 1);
	/* removed, and plugged in again */
	wr(HIRQ, 0x20);
	*gone = 1;
	tick(20000);
	assert((rd(HIRQ) & 0x20) && (rd(HRSL) & JMASK) == 0);
	assert(xfer(0x01) == 14);
	*gone = 0;
	usb_set_plugged(0);
	usb_set_plugged(1);
	assert(*claimed == 3 && *open == 1);
	max3421e_init(&ctx, set_irq);
	start(USB_LOW);
	enumerate(1);
	assert(xfer(0x01) == 4);
}

static int *claimed, *opened;
static void check_released(void) {
	if (claimed && (*claimed || *opened)) {
		printf("USB device has not been released\n");
		_Exit(1);
	}
}

int main(int argc, char *argv[]) {
	const char *test = argc > 1 ? argv[1] : "";
	alarm_context_init(&ctx, "test");
	usb_init();
	assert(usb_option("foo") < 0);
	if (!strcmp(test, "kbd") || !strcmp(test, "out") || !strcmp(test, "int")) assert(!usb_option("kbd"));
	else if (!strcmp(test, "mouse")) assert(!usb_option("mouse"));
	else if (!strcmp(test, "hub")) assert(!usb_option("kbd") && !usb_option("mouse") && usb_option("kbd") < 0);
	else if (!strcmp(test, "host")) {
		void *so = dlopen("libusb-1.0.so.0", RTLD_NOW);
		claimed = dlsym(so, "fake_claimed");
		opened = dlsym(so, "fake_open");
		atexit(check_released);		/* runs after the one in usbhost.c */
		assert(!usbhost_open("1234:9999") && !usbhost_open("3.8") && !usbhost_open("xyz"));
		*(int *)dlsym(so, "fake_open_error") = -3;
		assert(!usbhost_open("3.7"));
		*(int *)dlsym(so, "fake_open_error") = 0;
		assert(!usb_option("host:1234:5678"));
	}
	assert(!usb_start());
	max3421e_init(&ctx, set_irq);
	if (!strcmp(test, "kbd")) test_kbd();
	else if (!strcmp(test, "mouse")) test_mouse();
	else if (!strcmp(test, "hub")) test_hub();
	else if (!strcmp(test, "out")) test_out();
	else if (!strcmp(test, "int")) test_int();
	else if (!strcmp(test, "none")) test_none();
	else if (!strcmp(test, "host")) test_host();
	else return 2;
	printf("USB %s tests passed\n", test);
	return 0;
}
