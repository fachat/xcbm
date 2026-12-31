
#include 	<stdio.h>
#include	<stdlib.h>
#include	<string.h>
#include	<getopt.h>
#include	<time.h>
#include	<sys/stat.h>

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
void piavia_config_init(void);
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
#include	"ef936x.h"
#include	"hsg.h"
#include	"max3421e.h"
#include	"usbdev.h"
#include	"usbinput.h"
#include	"sdlmenu.h"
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
 *   HSG			the FPGA has the EF9365/EF9366 drawing engine (r63 = 255 of the
 *			Viccy), and emulates the HSG card at $af00 (register bank $fc).
 *			This is the default, use '-HSG' to remove it. Not with CPLD
 *   RTC=yyyymmdd-hhmm	RTC start time
 */
/* RTC time source: emulated time, or the host clock with REALCLK */
static int rtc_realclk;

void upet_rtc_set_clock(void) {
	rtc_set_time_source(rtc_realclk ? NULL : cpu_get_ns);
}

enum {
	HW_UART1, HW_UART2, HW_LOW32KFONLY, HW_CPLD, HW_VIAPIATESTS, HW_REALCLK,
	HW_USB, HW_EXTRAM, HW_I2C, HW_I2CSWITCH, HW_HDMI, HW_HSG, HW_NUM
};

static const char *hw_names[HW_NUM] = {
	"UART1", "UART2", "LOW32KFONLY", "CPLD", "VIAPIATESTS", "REALCLK",
	"USB", "EXTRAM", "I2C", "I2CSWITCH", "HDMI", "HSG"
};

#define	HW_DEFAULTS	{ 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1 }
static const int hw_defaults[HW_NUM] = HW_DEFAULTS;

/* what the emulated machine has */
static int hw_enabled[HW_NUM] = HW_DEFAULTS;

/* what is set in the menu, for the next start. The same until it is changed there */
static int hw_next[HW_NUM] = HW_DEFAULTS;

/*
 * Evaluate the list. rtc_start (14 bytes) gets the RTC start time, if given.
 * Returns NULL if ok, or the entry with the error (*len characters)
 */
static const char *hw_parse(const char *list, int *next, char *rtc_start, size_t *lenp) {
	const char *p = list;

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
		*lenp = len;
		if (!signed_option && len == 17 && !strncmp(p, "RTC=", 4)) {
			memcpy(rtc_start, p + 4, 13);
			rtc_start[13] = '\0';
			if (!end) break;
			p = end + 1;
			continue;
		}
		for (index = 0; index < HW_NUM; index++) {
			if (len == strlen(hw_names[index]) && !strncmp(p, hw_names[index], len)) break;
		}
		if (index == HW_NUM) return p;
		next[index] = on;
		if (!end) break;
		p = end + 1;
	} while (1);

	return NULL;
}

static void hw_apply(void) {
	const int *enabled = hw_enabled;

	upet_serial_configure(enabled[HW_UART1], enabled[HW_UART2]);
	mem_set_low32k_fonly(enabled[HW_LOW32KFONLY] || enabled[HW_CPLD]);
	mem_set_no_hibank(enabled[HW_LOW32KFONLY] || enabled[HW_CPLD]);
	ctrl_set_cpld(enabled[HW_CPLD]);
	piavia_set_fixture(enabled[HW_VIAPIATESTS]);
	rtc_realclk = enabled[HW_REALCLK];
	upet_rtc_set_clock();
	max3421e_set_fitted(enabled[HW_USB]);
	mem_set_extram(enabled[HW_EXTRAM]);
	ef936x_set_ext_ram(enabled[HW_EXTRAM] ? mem_ext_ram(1) : NULL);
	hsg_set_fitted(enabled[HW_HSG] && !enabled[HW_CPLD]);
	i2c_configure(enabled[HW_I2C] && !enabled[HW_CPLD], enabled[HW_I2CSWITCH], enabled[HW_HDMI]);
}

int upet_hardware_option(const char *list) {
	int next[HW_NUM];
	char rtc_start[14] = "";
	const char *err;
	size_t len;

	memcpy(next, hw_enabled, sizeof(next));
	err = hw_parse(list, next, rtc_start, &len);
	if (err) {
		fprintf(stderr, "Unknown hardware simulation: '%.*s'\n", (int)len, err);
		return -1;
	}
	if (*rtc_start && rtc_check_start(rtc_start)) {
		fprintf(stderr, "Invalid RTC startup time: '%s'\n", rtc_start);
		return -1;
	}
	memcpy(hw_enabled, next, sizeof(hw_enabled));
	memcpy(hw_next, next, sizeof(hw_next));
	if (*rtc_start) rtc_set_start(rtc_start);
	hw_apply();
	return 0;
}

/*
 * The machine that the identification registers report (-M). This also sets the
 * hardware that only some of the boards have; -H after -M can still change it.
 * The names are those of the FPGA projects.
 */
#define	MACHINE_DEFAULT	0

static const struct machine_s {
	const char	*name;
	int		hwid_l;		// board family / FPGA generation
	int		version;	// board version
	const char	*text;
	int		extram, i2c, i2cswitch, hdmi;
} machines[] = {
	/* the emulator itself: family 3, and no FPGA */
	{ "emulator",		0x30, 0x02, "XUPET 0.2",	0, 1, 1, 1 },
	{ "micropet30b",	0x01, 0x30, "MICROPET 3.0B",	0, 0, 0, 0 },
	{ "micropet31a",	0x01, 0x31, "MICROPET 3.1A",	0, 0, 0, 0 },
	{ "ultracpu14a",	0x11, 0x14, "ULTRACPU 1.4A",	0, 0, 0, 0 },
	{ "ultracpu20a",	0x11, 0x20, "ULTRACPU 2.0A",	0, 0, 0, 0 },
	{ "ultracpu21a",	0x11, 0x21, "ULTRACPU 2.1A",	0, 0, 0, 0 },
	{ "ultracpu30a",	0x12, 0x30, "ULTRACPU 3.0A",	1, 1, 1, 1 },
	{ "ultracpu31a",	0x12, 0x31, "ULTRACPU 3.1A",	1, 1, 1, 1 },
	{ "ultipet12a",		0x21, 0x12, "ULTIPET 1.2A",	0, 1, 0, 0 },
	{ "ultipet13a",		0x21, 0x13, "ULTIPET 1.3A",	0, 1, 0, 0 },
	{ "ultipet13ahdmi",	0x21, 0x13, "ULTIPET 1.3AH",	0, 1, 0, 0 },
};
#define	NUM_MACHINES	((int)(sizeof(machines) / sizeof(machines[0])))

/* what is emulated, and what is set in the menu for the next start */
static int machine = MACHINE_DEFAULT;
static int machine_next = MACHINE_DEFAULT;

static int machine_find(const char *name) {
	int i;
	for (i = 0; i < NUM_MACHINES; i++) {
		if (!strcmp(machines[i].name, name)) return i;
	}
	return -1;
}

/* the hardware that comes with the machine */
static void machine_hardware(int index, int *hw) {
	const struct machine_s *m = &machines[index];

	hw[HW_LOW32KFONLY] = 0;
	hw[HW_CPLD] = 0;
	hw[HW_EXTRAM] = m->extram;
	hw[HW_I2C] = m->i2c;
	hw[HW_I2CSWITCH] = m->i2cswitch;
	hw[HW_HDMI] = m->hdmi;
}

/*
 * Set the identification. The build date in the text is the one of the emulator, also
 * when it reports a real board, i.e. the date of the executable
 */
void upet_machine_apply(void) {
	char text[CTRL_IDENT_LEN + 1];
	struct stat st;
	size_t n;

	n = snprintf(text, sizeof(text), "%s", machines[machine].text);
	if (stat("/proc/self/exe", &st) == 0) {
		/* leaves the text as it is, if it does not fit */
		if (!strftime(text + n, sizeof(text) - n, " %Y%m%d-%H%M", localtime(&st.st_mtime)))
			text[n] = 0;
	}
	ctrl_set_ident(machines[machine].hwid_l, machines[machine].version, text);
}

int upet_machine_option(const char *name) {
	int i, index = machine_find(name);

	if (index < 0) {
		fprintf(stderr, "Unknown machine: '%s'. Known are:", name);
		for (i = 0; i < NUM_MACHINES; i++) fprintf(stderr, " %s", machines[i].name);
		fprintf(stderr, "\n");
		return -1;
	}
	machine = machine_next = index;
	machine_hardware(index, hw_enabled);
	memcpy(hw_next, hw_enabled, sizeof(hw_next));
	upet_machine_apply();
	hw_apply();
	return 0;
}

/*
 * Hardware in the menu and in the saved options. Most of it can only be set up
 * when the emulator starts (e.g. the serial ports, or the clock of the CPLD
 * version), so a change is only used after a restart.
 */
static int hw_started;

static const char *hw_value(int index) {
	if (hw_next[index] != hw_enabled[index])
		return hw_next[index] ? "on (after restart)" : "off (after restart)";
	return hw_next[index] ? "on" : "off";
}

static int hw_toggle(int index) {
	hw_next[index] = !hw_next[index];
	if (hw_next[index] != hw_enabled[index])
		config_message("Hardware changes are used after a restart (r).");
	return CFG_STAY;
}

static const char *machine_value(int arg) {
	static char value[40];

	(void) arg;
	snprintf(value, sizeof(value), "%s%s", machines[machine_next].name,
		machine_next != machine ? " (after restart)" : "");
	return value;
}

/* select the next machine, together with its hardware */
static int machine_toggle(int arg) {
	(void) arg;
	machine_next = (machine_next + 1) % NUM_MACHINES;
	machine_hardware(machine_next, hw_next);
	if (machine_next != machine)
		config_message("Hardware changes are used after a restart (r).");
	return CFG_STAY;
}

static cfgmode_t hw_cmds[] = {
	{ "m", machine_toggle, "Machine that is identified, sets 3, 4, 8-b", machine_value },
	{ "1", hw_toggle, "UART1        serial port 1", hw_value, HW_UART1 },
	{ "2", hw_toggle, "UART2        serial port 2", hw_value, HW_UART2 },
	{ "3", hw_toggle, "LOW32KFONLY  old FPGA: $e802 only maps Fast RAM", hw_value, HW_LOW32KFONLY },
	{ "4", hw_toggle, "CPLD         CPLD version of the Micro-PET", hw_value, HW_CPLD },
	{ "5", hw_toggle, "VIAPIATESTS  userport test fixture", hw_value, HW_VIAPIATESTS },
	{ "6", hw_toggle, "REALCLK      RTC runs on the host clock", hw_value, HW_REALCLK },
	{ "7", hw_toggle, "USB          MAX3421E USB host controller", hw_value, HW_USB },
	{ "8", hw_toggle, "EXTRAM       1M extended RAM (Ultra-CPU 3.0A)", hw_value, HW_EXTRAM },
	{ "9", hw_toggle, "I2C          I2C master (Ultra-CPU 3.0A)", hw_value, HW_I2C },
	{ "a", hw_toggle, "I2CSWITCH    I2C busses behind a TCA9548A", hw_value, HW_I2CSWITCH },
	{ "b", hw_toggle, "HDMI         monitor at the HDMI port", hw_value, HW_HDMI },
	{ "c", hw_toggle, "HSG          drawing engine and HSG card", hw_value, HW_HSG },
	{ "r", config_cmd_restart, "Restart the emulator with the current settings" },
	{ NULL }
};

static cfgmode_t hw_menu[] = {
	{ "h", NULL, "Hardware options (-H)", NULL, 0, hw_cmds },
	{ NULL }
};

static void hw_save(FILE *fp, const char *name) {
	int i;
	fprintf(fp, "%s=", name);
	for (i = 0; i < HW_NUM; i++)
		fprintf(fp, "%s%s%s", i ? "," : "", hw_next[i] ? "" : "-", hw_names[i]);
	fprintf(fp, "\n");
}

static void hw_set(const int *next) {
	memcpy(hw_next, next, sizeof(hw_next));
	if (!hw_started) {
		memcpy(hw_enabled, next, sizeof(hw_enabled));
		hw_apply();
	}
}

static void hw_reset(void) {
	hw_set(hw_defaults);
}

static int hw_load(const char *value) {
	char rtc_start[14] = "";
	int next[HW_NUM];
	size_t len;

	memcpy(next, hw_next, sizeof(next));
	/* the RTC start time is only for the command line */
	if (hw_parse(value, next, rtc_start, &len) || *rtc_start) return -1;
	hw_set(next);
	return 0;
}

/* saved separately from the hardware, so this does not change the hardware */
static void machine_set(int index) {
	machine_next = index;
	if (!hw_started) {
		machine = index;
		upet_machine_apply();
	}
}

static void machine_save(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, machines[machine_next].name);
}

static int machine_load(const char *value) {
	int index = machine_find(value);

	if (index < 0) return -1;
	machine_set(index);
	return 0;
}

static void machine_reset(void) {
	machine_set(MACHINE_DEFAULT);
}

static const config_saved_t machine_saved = { "machine", machine_save, machine_load, machine_reset };

static const config_saved_t hw_saved = { "hardware", hw_save, hw_load, hw_reset };

static config_t sdcard_pars[] = {
	{ "sdcard", 'S', "imgpath", sdcard_set_img, "Set the path for the emulated SD card" },
	{ "rtc", 'C', "imgpath", rtc_set_img, "Set the path for the emulated RTC chip memory" },
	{ "machine", 'M', "name", upet_machine_option, "Machine to identify as: emulator (default), micropet30b, micropet31a, ultracpu14a, ultracpu20a, ultracpu21a, ultracpu30a, ultracpu31a, ultipet12a, ultipet13a, ultipet13ahdmi. Also sets the matching hardware options, so use -H after it" },
	{ "hardware", 'H', "list", upet_hardware_option, "UART1,UART2,LOW32KFONLY,CPLD,VIAPIATESTS,REALCLK,USB,EXTRAM,I2C,I2CSWITCH,HDMI,HSG enable/disable (-X disables), RTC=yyyymmdd-hhmm" },
	{ NULL }
};

/*
 * CS/A bus access in sync with the 1 MHz clock? The memory mapped registers of the video
 * controller are none (see vid_sel in Top.vhd)
 */
static int is_bus(unsigned int addr) {
	return mem_is_bus(addr) &&
		!((addr & 0xffff00) == 0xe800 && viccy2_is_selected(addr));
}

int main(int argc, char *argv[])
{
	int er=0;
	
	loginit("upet.log");

	setbinprefix("upet", argv[0]);

	mon_setup();

	config_init();

	rtc_init();

	config_register(sdcard_pars);
	upet_machine_apply();
	config_register_saved(&machine_saved);
	config_register_saved(&hw_saved);
	config_register_cmds(hw_menu);
	piavia_config_init();
	sdlmenu_config_init();

	// init virtual device table
	devices_init();

	vdrive_init();
	//vdrive_setdrive(drive_unit,0,drive_path);

	label_init();

	spi_init();

	usb_init();

	mem_init();

	logout(4,"65816-Emulation \n(c) 1993/2023 A.Fachat");

	config_load_saved("upet", argc, argv);

	int e = config_parse(argc, argv);
	if (e < 0) {
		exit(1);
	}
	if (e < argc) {
		printf("Unknown extra parameter(s) %s ...\n", argv[e]);
		exit(1);
	}

	hw_started = 1;

	// before the terminal is set up, as this may print errors
	if (usb_start()) {
		exit(1);
	}

	spi_start();
	mem_start();

	cur_init();

	CPU *cpu = cpu_init("main", 1000000, 16, 0, UPETPAGESMASK);
	// 13.5 MHz memory clock with stretched cycles, bogus cycles and 1 MHz bus sync
	cpu_set_cycle_model(is_bus);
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
	viccy2_set_clock(cpu_get_qclk);
	viccy2_init(&cpu->bus->actx, mem_video_ram(), have_display);
	key_init(cpu->bus);	
	// the boot menu runs in native mode: shifted digits as PET shift + digit
	key_set_menu_digits(cpu_is_native);
	// USB chip and devices. Also takes the input of the display window,
	// and passes it on to the PET keyboard (sdlkeys.c) or a USB device
	usb_input_init(cpu->bus, have_display);
	// emulator menu also in the display window
	sdlmenu_init();

	if (io_init(cpu->bus)) exit(EXIT_FAILURE);

	//vdrive_setdrive(8,0,".");

	stop_init();

	mon_init();
	mon_register_cpu(cpu);

	speed_set_percent(100);

	cpu_run();
	
	return(er);	
}



