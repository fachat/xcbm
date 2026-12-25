
#include 	<stdio.h>
#include	<stdlib.h>
#include	<string.h>
#include	<getopt.h>

//#include	<time.h>
#include	<math.h>

#include  	"log.h"

#include	"types.h"
#include	"alarm.h"
#include	"bus.h"
#include	"cpu.h"
#include	"emu65816.h"
#include	"ccurses.h"
#include	"devices.h"
#include	"vdrive.h"
#include	"mem.h"
#include	"upetmem.h"
#include	"ctrl.h"

void piavia_set_fixture(int flag);
#include	"mon.h"
#include	"stop.h"
#include	"labels.h"
#include	"config.h"
#include	"spi.h"
#include	"sdcard.h"
#include	"rtc.h"

#include	"io.h"
#include	"video.h"
#include	"speed.h"
#include	"keys.h"
#include	"vdrive.h"

#include	"graphlib.h"
#include	"viccy2.h"
#include	"sdlkeys.h"
#include	"serial.h"
#include	"i2c.h"
#include	"max3421e.h"
#include	"usbdev.h"
#include	"usbinput.h"
#include	"upetemu.h"


void usage(void) {
	printf(
 		"xupet is a Micro-PET emulator for curses based Un*x systems\n"
		" xupet [options]\n"
 		"Options:\n"
	);
 	config_print();
  	exit(1);
}

static int sdcard_set_img(const char *name) {

	sdcard_set_path(name);
	sdcard_attach();

	return 0;
}

static int rtc_set_img(const char *name) {
	return rtc_set_path(name);
}

/*
 * hardware simulation options (-H), comma separated:
 *   UART1, UART2	enable the serial ports (prefix with '-' to disable)
 *   LOW32KFONLY	old FPGA: the low 32k bank register $e802 only selects
 *			one of the 16 Fast RAM pages, and there is no high 32k
 *			bank register $e80b (prefix '-' to disable).
 *			Default is the wide mapping ($00-$0f Fast RAM, $10-$1f
 *			Video RAM, $20-$3f CS/A bus)
 *   CPLD		emulate the CPLD Micro-PET: video control at $e800, no
 *			colour RAM, only CRTC R9 and R12, 640x480 60 Hz, and the
 *			low 32k bank as with LOW32KFONLY, no $e80b (prefix '-' to disable)
 *   VIAPIATESTS		wire the userport test fixture of the pet_viapia_tests:
 *			PA0-PA1, PA2-PA3, PA5-PA6, PA4-PB3, PA7-CB2,
 *			PIA1 PA7 (DIAG)-CB1, CA2-CA1 (prefix '-' to disable)
 *   REALCLK		let the RTC run on the host clock instead of the
 *			emulated time (prefix '-' to disable)
 *   USB			the MAX3421E USB host controller is fitted. This is the
 *			default, use '-USB' to remove it. The USB devices are
 *			plugged in with -U
 *   EXTRAM		the extended RAM of the Ultra-CPU 3.0A is fitted: 1M
 *			more in CPU banks $20-$27 (extended Fast RAM) and
 *			$28-$2f (extended Video RAM), also mapped by $e802 and
 *			$e80b with $40-$5f (prefix '-' to disable)
 *   I2C			the I2C master at $e80c-$e80f is fitted, as in the Ultra-CPU
 *			3.0A. This is the default, use '-I2C' to remove it.
 *			Not with CPLD
 *   I2CSWITCH		the I2C busses are behind a TCA9548A I2C switch at $70.
 *			This is the default; with '-I2CSWITCH' all I2C devices are
 *			on a single bus
 *   HDMI		a monitor is connected to the HDMI port, and can be read
 *			through I2C (bus 3 of the switch). This is the default,
 *			use '-HDMI' to unplug it
 *   RTC=yyyymmdd-hhmm	RTC start time
 */
/* RTC time source: emulated time, or the host clock with REALCLK */
static int rtc_realclk;

void upet_rtc_set_clock(void) {
	rtc_set_time_source(rtc_realclk ? NULL : cpu_get_ns);
}

int upet_hardware_option(const char *list) {
	static int enabled[11] = { 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1 };
	int next[11];
	const char *p = list;
	char rtc_start[14] = "";

	memcpy(next, enabled, sizeof(next));

	do {
		const char *end = strchr(p, ',');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		int on = 1, index, signed_option = 0;
		if (len && (*p == '+' || *p == '-')) {
			signed_option = 1;
			on = *p != '-';
			p++;
			len--;
		}
		if (!signed_option && len == 17 && !strncmp(p, "RTC=", 4)) {
			memcpy(rtc_start, p + 4, 13);
			rtc_start[13] = '\0';
			if (rtc_check_start(rtc_start)) {
				fprintf(stderr, "Invalid RTC startup time: '%s'\n", rtc_start);
				return -1;
			}
			if (!end) break;
			p = end + 1;
			continue;
		}
		if (len == 5 && !strncmp(p, "UART1", len)) index = 0;
		else if (len == 5 && !strncmp(p, "UART2", len)) index = 1;
		else if (len == 11 && !strncmp(p, "LOW32KFONLY", len)) index = 2;
		else if (len == 4 && !strncmp(p, "CPLD", len)) index = 3;
		else if (len == 11 && !strncmp(p, "VIAPIATESTS", len)) index = 4;
		else if (len == 7 && !strncmp(p, "REALCLK", len)) index = 5;
		else if (len == 3 && !strncmp(p, "USB", len)) index = 6;
		else if (len == 6 && !strncmp(p, "EXTRAM", len)) index = 7;
		else if (len == 3 && !strncmp(p, "I2C", len)) index = 8;
		else if (len == 9 && !strncmp(p, "I2CSWITCH", len)) index = 9;
		else if (len == 4 && !strncmp(p, "HDMI", len)) index = 10;
		else {
			fprintf(stderr, "Unknown hardware simulation: '%.*s'\n", (int)len, p);
			return -1;
		}
		next[index] = on;
		if (!end) break;
		p = end + 1;
	} while (1);

	memcpy(enabled, next, sizeof(enabled));
	if (*rtc_start) rtc_set_start(rtc_start);
	upet_serial_configure(enabled[0], enabled[1]);
	mem_set_low32k_fonly(enabled[2] || enabled[3]);
	mem_set_no_hibank(enabled[2] || enabled[3]);
	ctrl_set_cpld(enabled[3]);
	piavia_set_fixture(enabled[4]);
	rtc_realclk = enabled[5];
	upet_rtc_set_clock();
	max3421e_set_fitted(enabled[6]);
	mem_set_extram(enabled[7]);
	i2c_configure(enabled[8] && !enabled[3], enabled[9], enabled[10]);
	return 0;
}


static config_t sdcard_pars[] = {
	{ "sdcard", 'S', "imgpath", sdcard_set_img, "Set the path for the emulated SD card" },
	{ "rtc", 'C', "imgpath", rtc_set_img, "Set the path for the emulated RTC chip memory" },
	{ "hardware", 'H', "list", upet_hardware_option, "UART1,UART2,LOW32KFONLY,CPLD,VIAPIATESTS,REALCLK,USB,EXTRAM,I2C,I2CSWITCH,HDMI enable/disable (-X disables), RTC=yyyymmdd-hhmm" },
	{ NULL }
};

int main(int argc, char *argv[])
{
	int er=0;
	
	loginit("upet.log");

	setbinprefix("upet", argv[0]);

	mon_setup();

	config_init();

	rtc_init();

	config_register(sdcard_pars);

	// init virtual device table
	devices_init();

	vdrive_init();
	//vdrive_setdrive(drive_unit,0,drive_path);

	label_init();

	spi_init();

	usb_init();

	mem_init();

	logout(4,"65816-Emulation \n(c) 1993/2023 A.Fachat");

	int e = config_parse(argc, argv);
	if (e < 0) {
		exit(1);
	}
	if (e < argc) {
		printf("Unknown extra parameter(s) %s ...\n", argv[e]);
		exit(1);
	}

	// before the terminal is set up, as this may print errors
	if (usb_start()) {
		exit(1);
	}

	spi_start();
	mem_start();

	cur_init();

	CPU *cpu = cpu_init("main", 1000000, 16, 0, UPETPAGESMASK);
	// 13.5 MHz memory clock with stretched cycles, bogus cycles and 1 MHz bus sync
	cpu_set_cycle_model(mem_is_bus);
	// the RTC runs on the emulated time, like the real chip relative to the
	// CPU, or on the host clock with -H REALCLK
	upet_rtc_set_clock();

	video_init(cpu->bus, 1000000/50);

	int have_display = graphlib_init() == 0;
	if (!have_display) {
		logout(0, "graphlib not found - falling back to curses");
	} else if (atexit(graphlib_cleanup) != 0) {
		logout(0, "could not register SDL cleanup");
		graphlib_cleanup();
		exit(EXIT_FAILURE);
	}
	viccy2_init(&cpu->bus->actx, mem_video_ram(), have_display);
	key_init(cpu->bus);	
	// the boot menu runs in native mode: shifted digits as PET shift + digit
	key_set_menu_digits(cpu_is_native);
	// USB chip and devices. Also takes the input of the display window,
	// and passes it on to the PET keyboard (sdlkeys.c) or a USB device
	usb_input_init(cpu->bus, have_display);

	if (io_init(cpu->bus)) exit(EXIT_FAILURE);

	//vdrive_setdrive(8,0,".");

	stop_init();

	mon_init();
	mon_register_cpu(cpu);

	speed_set_percent(100);

	cpu_run();
	
	return(er);	
}



