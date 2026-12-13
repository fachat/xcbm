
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

int upet_hardware_option(const char *list) {
	static int enabled[2];
	int next[2] = { enabled[0], enabled[1] };
	const char *p = list;
	char rtc_start[14] = "";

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
		else {
			fprintf(stderr, "Unknown hardware simulation: '%.*s'\n", (int)len, p);
			return -1;
		}
		next[index] = on;
		if (!end) break;
		p = end + 1;
	} while (1);

	enabled[0] = next[0];
	enabled[1] = next[1];
	if (*rtc_start) rtc_set_start(rtc_start);
	upet_serial_configure(enabled[0], enabled[1]);
	return 0;
}


static config_t sdcard_pars[] = {
	{ "sdcard", 'S', "imgpath", sdcard_set_img, "Set the path for the emulated SD card" },
	{ "rtc", 'C', "imgpath", rtc_set_img, "Set the path for the emulated RTC chip memory" },
	{ "hardware", 'H', "list", upet_hardware_option, "UART1,UART2 enable/disable, RTC=yyyymmdd-hhmm" },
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

	spi_start();
	mem_start();

	cur_init();

	CPU *cpu = cpu_init("main", 1000000, 16, 0, UPETPAGESMASK);

	video_init(cpu->bus, 1000000/60);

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
	if (have_display) {
		graphlib_set_key_callback(upet_sdl_key_event);
		graphlib_set_text_callback(upet_sdl_text_event);
	}

	if (io_init(cpu->bus)) exit(EXIT_FAILURE);

	//vdrive_setdrive(8,0,".");

	stop_init();

	mon_init();
	mon_register_cpu(cpu);

	speed_set_percent(100);

	cpu_run();
	
	return(er);	
}



