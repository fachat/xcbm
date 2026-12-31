/*
 * Headless runner for the PET burn-in test (software/cbm-burnin-tests)
 *
 * Boots the Micro-PET from the SPI flash image like xupet does, then after
 * a given number of cycles copies a PRG file into memory and jumps to its
 * machine code start ($0410 for pet_burnin). At the end, the 80 column
 * screen is printed to stdout, together with a trace of PC samples, so a
 * hang can be located.
 *
 * usage: test_burnin [--machine=name] [-H hwopts] [-R spi.rom] [-d romdir] [-k keys]
 *                    [-K runkeys] [-p cycles] [-8 0:dir]
 *                    <prgfile> <inject_cycles> <stop_cycles> [start_addr]
 *
 * With start_addr 0, the PRG is only loaded (and the BASIC end pointer set);
 * -K then types e.g. "run|" ('|' is RETURN) 1M cycles later, and -p presses
 * SPACE regularly for programs that wait for a key. -8 attaches a host
 * directory as IEEE-488 drive 8.
 *
 * With -U kbd (see xupet), the keys are typed on the emulated USB keyboard.
 *
 * Both cycle counts are counted from power-on.
 *
 * Exit status: 0 if the screen shows no "BAD" and contains at least one
 * "OK", 1 otherwise.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <unistd.h>

#include "lib65816/cpu.h"
#include "lib65816/cpuevent.h"

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "emu65816.h"
#include "ccurses.h"
#include "devices.h"
#include "vdrive.h"
#include "mem.h"
#include "upetmem.h"
#include "mon.h"
#include "stop.h"
#include "labels.h"
#include "config.h"
#include "spi.h"
#include "rtc.h"
#include "io.h"
#include "video.h"
#include "keys.h"
#include "viccy2.h"
#include "upetemu.h"
#include "usbdev.h"
#include "usbinput.h"

int upet_hardware_option(const char *list);
int upet_machine_option(const char *name);
void upet_machine_apply(void);
void upet_rtc_set_clock(void);

static const char *keys = "";
static int set_keys(const char *k) { keys = k; return 0; }
static const char *run_keys = "";
static int set_run_keys(const char *k) { run_keys = k; return 0; }
static unsigned long press_interval;
static unsigned long screen_interval;
static int set_screen(const char *k) { screen_interval = strtoul(k, NULL, 0); return 0; }
static unsigned int dump_addr, dump_len;
static int set_dump(const char *k) {
	char *e;
	dump_addr = strtoul(k, &e, 0);
	dump_len = (*e == ':') ? strtoul(e + 1, NULL, 0) : 256;
	return 0;
}
static int set_press(const char *k) { press_interval = strtoul(k, NULL, 0); return 0; }

static config_t hw_pars[] = {
	{ "machine", 0, "name", upet_machine_option, "machine to identify as, before -H" },
	{ "hardware", 'H', "list", upet_hardware_option, "hardware options" },
	{ "keys", 'k', "keys", set_keys, "keys to type at 3M cycles (e.g. boot menu choice, ^ shifts the next key, | is RETURN)" },
	{ "runkeys", 'K', "keys", set_run_keys, "keys to type 1M cycles after the PRG is loaded (e.g. run|)" },
	{ "dump", 'M', "addr:len", set_dump, "print a memory range (hex) at the end" },
	{ "screens", 'D', "cycles", set_screen, "print the screen every given number of cycles, when it has changed" },
	{ "press", 'p', "cycles", set_press, "after all keys are typed, press SPACE every given number of cycles" },
	{ NULL }
};

void usage(void) {
	config_print();
	exit(2);
}

static jmp_buf finished;
static alarm_t inject_alarm, stop_alarm, sample_alarm, key_alarm, screen_alarm;

static unsigned char prg[65536];
static long prglen;
static unsigned int prgaddr, startaddr = 0x0410;

#define	NSAMPLES	32
static unsigned int samples[NSAMPLES];
static int nsamples;

/*
 * Alarms can run in the middle of an instruction (the cycle model advances
 * the clock with each memory access), so the injection itself - which
 * changes the CPU registers - is done at the next instruction boundary.
 */
static struct CPUEvent inject_ev;
static unsigned long inject_clk;

static void inject_now(word32 timestamp) {
	long i;
	(void)timestamp;
	for (i = 0; i < prglen; i++) {
		setbyt(prgaddr + i, prg[i]);
	}
	if (startaddr == 0) {
		// load only, like LOAD: set the end of the BASIC program, so
		// that it can be started with RUN (BASIC 4: $2a/$2b)
		unsigned int end = prgaddr + prglen;
		setbyt(0x2a, end & 0xff);
		setbyt(0x2b, end >> 8);
		fprintf(stderr, "loaded %ld bytes at $%04x (clk=%lu)\n", prglen, prgaddr, inject_clk);
		return;
	}
	// emulation mode, bank 0, interrupts off
	E = 1;
	P |= 0x34;
	D.W = 0;
	DB = 0;
	S.W = 0x01ff;
	PC.B.PB = 0;
	PC.W.PC = startaddr;
	fprintf(stderr, "injected %ld bytes at $%04x, start at $%04x (clk=%lu)\n",
		prglen, prgaddr, startaddr, inject_clk);
}

static void inject_cb(alarm_t *alarm, CLOCK now) {
	(void)now;
	inject_clk = (unsigned long) alarm->context->clk;
	clr_alarm_clock(alarm);
	CPUEvent_schedule(&inject_ev, 0, inject_now);
}

static char scr2asc(unsigned char c);

/* with -p or -D, show each new screen before SPACE is pressed (tests that
   wait for a key between groups scroll their results off the screen) */
static void dump_screen_if_changed(void) {
	static unsigned char last[2000];
	unsigned char cur[2000];
	int i, x;
	for (i = 0; i < 2000; i++) cur[i] = peekbyt(0x8000 + i);
	if (!memcmp(cur, last, sizeof(cur))) return;
	memcpy(last, cur, sizeof(cur));
	printf("---- screen before key ----\n");
	for (i = 0; i < 25; i++) {
		char line[81];
		for (x = 0; x < 80; x++) line[x] = scr2asc(cur[i * 80 + x]);
		line[80] = 0;
		for (x = 79; x >= 0 && line[x] == ' '; x--) line[x] = 0;
		if (*line) printf("%s\n", line);
	}
}

static int return_down;

static void key_cb(alarm_t *alarm, CLOCK now) {
	(void)now;
	if (return_down) {
		key_host_event(0, 13, 0);
		return_down = 0;
		set_alarm_clock_plus(alarm, 50000);
		return;
	}
	if (!*keys && *run_keys && alarm->clk >= inject_clk + 1000000 && inject_clk) {
		keys = run_keys;
		run_keys = "";
	}
	if (*keys && usb_input_char(*keys == '|' ? 13 : *keys)) {
		keys++;
		set_alarm_clock_plus(alarm, 100000);
		return;
	}
	if (*keys == '|') {
		key_host_event(0, 13, 1);
		return_down = 1;
		keys++;
		set_alarm_clock_plus(alarm, 50000);
		return;
	}
	if (*keys) {
		int shifted = 0;
		// '^' types the next key with shift (e.g. "^8" for the compatible boot)
		if (*keys == '^' && keys[1]) {
			shifted = 1;
			keys++;
		}
		key_host_text(*keys, shifted);
		keys++;
		set_alarm_clock_plus(alarm, 100000);
	} else if (*run_keys) {
		// wait until the PRG is loaded
		set_alarm_clock_plus(alarm, 100000);
	} else if (press_interval) {
		dump_screen_if_changed();
		key_host_text(' ', 0);
		set_alarm_clock_plus(alarm, press_interval);
	} else {
		clr_alarm_clock(alarm);
	}
}

static void sample_cb(alarm_t *alarm, CLOCK now) {
	(void)now;
	samples[nsamples % NSAMPLES] = (PC.B.PB << 16) | PC.W.PC;
	nsamples++;
	set_alarm_clock_plus(alarm, 250000);
}

static void dump_screen_if_changed(void);

static void screen_cb(alarm_t *alarm, CLOCK now) {
	(void)now;
	dump_screen_if_changed();
	set_alarm_clock_plus(alarm, screen_interval);
}

static void stop_cb(alarm_t *alarm, CLOCK now) {
	(void)alarm; (void)now;
	longjmp(finished, 1);
}

static char scr2asc(unsigned char c) {
	c &= 0x7f;
	if (c == 0) return '@';
	if (c < 0x20) return c + 0x40;
	if (c < 0x40) return c;
	if (c < 0x60) return c - 0x40 + 0x60;	// graphics -> lower case letters
	return '.';
}

int main(int argc, char *argv[]) {
	int i, ok;
	unsigned long inject, run;
	FILE *f;
	CPU *cpu;
	char line[81];
	int bad = 0, good = 0;

	loginit("test_burnin.log");
	config_init();
	rtc_init();
	devices_init();
	vdrive_init();
	label_init();
	spi_init();
	usb_init();
	mem_init();

	config_register(hw_pars);
	upet_machine_apply();
	optind = config_parse(argc, argv);
	if (optind < 0) return 2;
	if (argc - optind < 3) {
		fprintf(stderr, "usage: %s [-H hw] [-R rom] [-d romdir] prg inject_cycles stop_cycles [start]\n", argv[0]);
		return 2;
	}
	f = fopen(argv[optind], "rb");
	if (!f) { perror(argv[optind]); return 2; }
	prglen = (long) fread(prg, 1, sizeof(prg), f);
	fclose(f);
	prgaddr = prg[0] | (prg[1] << 8);
	memmove(prg, prg + 2, prglen - 2);
	prglen -= 2;
	inject = strtoul(argv[optind + 1], NULL, 0);
	run = strtoul(argv[optind + 2], NULL, 0);
	if (argc - optind > 3) startaddr = strtoul(argv[optind + 3], NULL, 0);

	if (usb_start()) return 2;
	spi_start();
	mem_start();

	cpu = cpu_init("main", 1000000, 16, 0, UPETPAGESMASK);
	// 13.5 MHz memory clock with stretched cycles, bogus cycles and 1 MHz bus sync
	cpu_set_cycle_model(mem_is_bus);
	// the RTC runs on the emulated time (or the host clock with -H REALCLK)
	upet_rtc_set_clock();
	video_init(cpu->bus, 1000000/50);
	viccy2_set_clock(cpu_get_qclk);
	viccy2_init(&cpu->bus->actx, mem_video_ram(), 0);
	key_init(cpu->bus);
	// the boot menu runs in native mode: shifted digits as PET shift + digit
	key_set_menu_digits(cpu_is_native);
	usb_input_init(cpu->bus, 0);
	if (io_init(cpu->bus)) return 2;
	mon_register_cpu(cpu);

	alarm_init(&inject_alarm, "inject", &cpu->bus->actx, inject_cb, 0, NULL);
	alarm_init(&sample_alarm, "sample", &cpu->bus->actx, sample_cb, 0, NULL);
	alarm_init(&stop_alarm, "stop", &cpu->bus->actx, stop_cb, 0, NULL);
	alarm_init(&key_alarm, "keys", &cpu->bus->actx, key_cb, 0, NULL);
	alarm_init(&screen_alarm, "screens", &cpu->bus->actx, screen_cb, 0, NULL);
	if (screen_interval) set_alarm_clock(&screen_alarm, inject + screen_interval);
	set_alarm_clock(&key_alarm, 3000000);
	set_alarm_clock(&inject_alarm, inject);
	set_alarm_clock(&sample_alarm, inject + 250000);
	set_alarm_clock(&stop_alarm, run);

	if (!setjmp(finished)) cpu_run();

	printf("---- screen ----\n");
	for (i = 0; i < 25; i++) {
		int x;
		for (x = 0; x < 80; x++) {
			line[x] = scr2asc(peekbyt(0x8000 + i * 80 + x));
		}
		line[80] = 0;
		for (x = 79; x >= 0 && line[x] == ' '; x--) line[x] = 0;
		printf("%s\n", line);
		if (strstr(line, "BAD")) bad++;
		if (strstr(line, "OK")) good++;
	}
	if (dump_len) {
		unsigned int a;
		printf("---- memory $%04x-$%04x ----", dump_addr, dump_addr + dump_len - 1);
		for (a = 0; a < dump_len; a++) {
			if (!(a & 15)) printf("\n%04x:", dump_addr + a);
			printf(" %02x", peekbyt(dump_addr + a));
		}
		printf("\n");
	}
	printf("---- last PC samples (every 250000 cycles) ----\n");
	for (i = (nsamples > NSAMPLES ? nsamples - NSAMPLES : 0); i < nsamples; i++) {
		printf("%06x ", samples[i % NSAMPLES]);
	}
	printf("\n");
	ok = (bad == 0 && good > 0);
	printf("result: %s (OK lines=%d, BAD lines=%d)\n", ok ? "PASS" : "FAIL", good, bad);
	return ok ? 0 : 1;
}
