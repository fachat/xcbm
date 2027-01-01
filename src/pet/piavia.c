
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"

#include "timer.h"
#include "video.h"
#include "keys.h"
#include "io.h"

#include "petio.h"
#include "pia.h"
#include "via.h"
#include "parallel.h"
#include "sound.h"
#include "config.h"


// PIA1
//
// port A:
// 	0-3: keyboard row select out
// 	4: cassette #1 switch in
// 	5: cassette #2 switch in
// 	6: EOI in
// 	7: DIAG in
//
// CA1:	Cassette #1 read in
// CA2: EOI out
//
// port B:
// 	0-7: keyboard col input
//
// CB1: vertical drive in (interrupt generator)
// CB2: cassette #1 motor out
//

PIA pia1;

static uchar key_row = 0;
static uchar vdrive = 0;

static uchar fixture_cb1_net(void);
static void fixture_update(void);
static int fixture;
extern VIA via;

static uchar pia1_get_porta(uchar origdata) {
	uchar rv = key_row;

	rv |= 0x30;	// unused cassette inputs

	if (!parallel_get_eoi()) {
		rv |= 0x40;
	}

	if (fixture) {
		// DIAG (userport pin 5) is wired to CB1 (pin 6), which the
		// VIA may drive as shift clock: bring it up to date
		via_catch_up(&via);
		rv |= (((pia1.data_a | ~pia1.ddir_a) & 0x80) && via_cb1_out_phi2(&via) != 0) ? 0x80 : 0;
	} else {
		rv |= 0x80;	// unused DIAG inputs
	}

	return rv; 
}

static void pia1_set_porta(uchar data, uchar dir) {

	// all input pins read as high
	key_row = (data | ~dir) & 0x0f;

	if (fixture) fixture_update();
}

static void pia1_set_ca2(uchar flag) {
	parallel_cpu_set_eoi(!flag);
}

static uchar pia1_get_portb(uchar origdata) {

	uchar rv = key_read_cols(key_row);
	
	//logout(0, "PIA1 read port B on row=%d as %02x", key_row, rv);

	return rv;
}

void io_set_vdrive(uchar flag) {

	//logout(0, "io_set_vdrive(%d)", flag);

	pia_cb1(&pia1, flag ? PIA_CX1_HIGH : PIA_CX1_LOW);
	vdrive = flag;
	// also on VIA PB5
	via_inputs_changed(&via);
}

// PIA2
//
// port A:
//	0-7: IEEE data in
//
// CA1: ATN in
// CA2: NDAC out
//
// port B:
//	0-7: IEEE data out
//
// CB1: SRQ in
// CB2: DAV out
//

PIA pia2;

static uchar pia2_get_porta(uchar origdata) {
	return parallel_get_bus();
}

static void pia2_set_ca2(uchar flag) {
	parallel_cpu_set_ndac(!flag);
}

static void pia2_set_portb(uchar data, uchar dir) {
	parallel_cpu_set_bus(data | ~dir);
}

static void pia2_set_cb2(uchar flag) {
	parallel_cpu_set_dav(!flag);
}


// VIA
//
// port A:
// 	0-7: userport output
//
// CA1: userport input
// CA2: graphics mode selector
//
// port B:
//	0: NDAC in
//	1: NRFD out
//	2: ATN out
//	3: Cassette write (#1 + #2 shared)
//	4: Cassette #2 motor
//	5: vertical drive input
//	6: NRFD in
//	7: DAV in
//
// CB1: Cassette #2 read
// CB2: userport out / shift register / sound
//

VIA via;

uchar portb;

static uchar via_get_portb(uchar outdata) {

	uchar rv = outdata & 0x1e;

	if (fixture) {
		// PB3 (userport pin 7) is wired to PA4 (pin H)
		rv = (rv & ~0x08) | ((via_pa_out(&via) & via_pb_out(&via) & 0x10) ? 0x08 : 0);
	}

	if (!parallel_get_ndac()) {
		rv |= 0x01;
	}
	if (!parallel_get_nrfd()) {
		rv |= 0x40;
	}
	if (!parallel_get_dav()) {
		rv |= 0x80;
	}

	if (vdrive) {
		rv |= 0x20;
	}

	return rv;
}

static void via_set_portb(uchar data, uchar dir) {

	data |= ~dir;

	parallel_cpu_set_nrfd(!(data & 0x02));
	parallel_cpu_set_atn(!(data & 0x04));

	if (fixture) fixture_update();
}

static void (*via_cb2_sound)(uchar flag, CLOCK clock);

static void via_set_cb2(uchar flag, CLOCK clock) {
	if (via_cb2_sound) via_cb2_sound(flag, clock);
	if (fixture) fixture_update();
}

static void (*pa_hook)(uchar pa);

void piavia_set_pa_hook(void (*hook)(uchar pa)) {
	pa_hook = hook;
}

static void via_set_out(uchar data, uchar dir) {
	// pin levels: driven, or pulled up
	if (pa_hook) pa_hook(data | (uchar) ~dir);
	if (fixture) fixture_update();
}

static void via_set_ca2(uchar flag) {
	(void) flag;
	if (fixture) fixture_update();
}

static void via_set_cb1(uchar flag, CLOCK clock) {
	(void) flag; (void) clock;
	if (fixture) fixture_update();
}

// ----------
// Userport test fixture of the pet_viapia_tests (-H VIAPIATESTS on the
// Micro-PET emulator). The connections, with userport pin names:
//
//	C (PA0) - D (PA1)		E (PA2) - F (PA3)
//	J (PA5) - K (PA6)		H (PA4) - 7 (PB3)
//	L (PA7) - M (CB2)		5 (PIA1 PA7, DIAG) - 6 (CB1)
//	B (CA1) - 11 (CA2)
//
// Each pair of pins is one net. Pins that are not driven are pulled up,
// and where two outputs drive a net, low wins.

static uchar fixture_cb1_net(void) {
	uchar pia = (pia1.data_a | ~pia1.ddir_a) & 0x80;
	int cb1 = via_cb1_out(&via);
	return pia && cb1 != 0;
}

static uchar via_get_porta(uchar outdata) {
	uchar pa = via_pa_out(&via);
	uchar pb = via_pb_out(&via);
	int cb2 = via_cb2_out(&via);
	uchar rv = 0;
	(void) outdata;

	if (!fixture) return 0xff;

	if ((pa & 0x03) == 0x03) rv |= 0x03;
	if ((pa & 0x0c) == 0x0c) rv |= 0x0c;
	if ((pa & 0x60) == 0x60) rv |= 0x60;
	if ((pa & 0x10) && (pb & 0x08)) rv |= 0x10;
	if ((pa & 0x80) && cb2 != 0) rv |= 0x80;
	return rv;
}

static void fixture_update(void) {
	int ca2 = via_ca2_out(&via);
	via_ca1(&via, ca2 != 0);
	via_cb1(&via, fixture_cb1_net());
	via_cb2(&via, (via_pa_out(&via) & 0x80) && via_cb2_out(&via) != 0);
	via_inputs_changed(&via);
}

static int initialised;

void piavia_set_fixture(int flag) {
	fixture = flag;
	if (initialised) fixture_update();
}


//------------------------------------------------------

// ----------
// sound output: command line, menu and saved option

static int sound_on = 1;

static int sound_switch(int on) {
	sound_on = on;
	return sound_set_enabled(on);
}

static int sound_load(const char *value) {
	int on = !strcmp(value, "on");

	if (!on && strcmp(value, "off")) return -1;
	sound_switch(on);
	return 0;
}

static void sound_save(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, sound_on ? "on" : "off");
}

static void sound_reset(void) {
	sound_switch(1);
}

static int sound_param(const char *par) {
	if (sound_load(par)) {
		printf("Sound must be 'on' or 'off'\n");
		return -1;
	}
	return 0;
}

static int sound_toggle(int arg) {
	if (sound_switch(!sound_on)) {
		config_message("There is no audio device, see the log file for the reason.");
	}
	return CFG_STAY;
}

static const char *sound_value(int arg) {
	if (!sound_on) return "off";
	return sound_is_open() ? "on" : "on (no device)";
}

static const config_saved_t sound_saved = { "sound", sound_save, sound_load, sound_reset };

static config_t sound_pars[] = {
	{ "sound", 's', "on|off", sound_param, "switch the sound output on or off (defaults to on)" },
	{ NULL }
};

static cfgmode_t sound_cmds[] = {
	{ "a", sound_toggle, "Audio (sound output)", sound_value },
	{ NULL }
};

// ----------
// key repeat: command line, menu and saved option

static const struct { const char *name, *text; } repeat_modes[] = {
	[KEY_REPEAT_OFF] =	{ "off", "off (only by the ROM)" },
	[KEY_REPEAT_CURSOR] =	{ "cursor", "cursor keys" },
	[KEY_REPEAT_ALL] =	{ "all", "all keys" }
};
#define	REPEAT_MODES	3

static int repeat_mode = KEY_REPEAT_OFF;

static void repeat_switch(int mode) {
	repeat_mode = mode;
	key_set_repeat(mode);
}

static int repeat_load(const char *value) {
	int i;

	for (i = 0; i < REPEAT_MODES; i++) {
		if (!strcmp(value, repeat_modes[i].name)) {
			repeat_switch(i);
			return 0;
		}
	}
	return -1;
}

static void repeat_save(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, repeat_modes[repeat_mode].name);
}

static void repeat_reset(void) {
	repeat_switch(KEY_REPEAT_OFF);
}

static int repeat_param(const char *par) {
	if (repeat_load(par)) {
		printf("Key repeat must be 'off', 'cursor' or 'all'\n");
		return -1;
	}
	return 0;
}

static int repeat_next(int arg) {
	repeat_switch((repeat_mode + 1) % REPEAT_MODES);
	return CFG_STAY;
}

static const char *repeat_value(int arg) {
	return repeat_modes[repeat_mode].text;
}

static const config_saved_t repeat_saved = { "key-repeat", repeat_save, repeat_load, repeat_reset };

static config_t repeat_pars[] = {
	{ "key-repeat", 'k', "off|cursor|all", repeat_param, "key repeat in the display window: off (only what the ROM repeats, default), only the cursor keys, or all keys" },
	{ NULL }
};

static cfgmode_t repeat_cmds[] = {
	{ "k", repeat_next, "Key repeat (in the display window)", repeat_value },
	{ NULL }
};

void piavia_config_init(void) {
	config_register(repeat_pars);
	config_register_saved(&repeat_saved);
	config_register_cmds(repeat_cmds);
	config_register(sound_pars);
	config_register_saved(&sound_saved);
	config_register_cmds(sound_cmds);
}

int piavia_init(BUS *bus) {

	parallel_init();

	// ----------
	// PIA1
	pia_init(&pia1, bus, "PIA1");

	pia1.get_port_a_in = pia1_get_porta;
	pia1.set_port_a_out = pia1_set_porta;
	pia1.set_ca2_out = pia1_set_ca2;

	pia1.get_port_b_in = pia1_get_portb;
	
	// interrupts
	pia1.set_interrupt = cpu_set_irq;
	pia1.int_num = PIA1_INT_MASK;

	// ----------
	// PIA2
	pia_init(&pia2, bus, "PIA2");

	// IEEE data
	pia2.get_port_a_in = pia2_get_porta;
	pia2.set_port_b_out = pia2_set_portb;
	pia2.set_ca2_out = pia2_set_ca2;
	pia2.set_cb2_out = pia2_set_cb2;

	// interrupts
	pia2.set_interrupt = cpu_set_irq;
	pia2.int_num = PIA2_INT_MASK;

	// ----------
	// VIA
	via_init(&via, bus, "VIA");

	via.get_port_a_in = via_get_porta;
	via.set_port_a_out = via_set_out;
	via.set_ca2_out = via_set_ca2;
	via.get_port_b_in = via_get_portb;
	via.set_port_b_out = via_set_portb;
	via.set_cb1_out = via_set_cb1;
	via.set_cb2_out = via_set_cb2;
	// also when there is no sound, as it can be switched on in the menu
	sound_init(&bus->actx, 1000000);
	via_cb2_sound = sound_set_level;

	// interrupts
	via.set_interrupt = cpu_set_irq;
	via.int_num = VIA_INT_MASK;

	initialised = 1;
	if (fixture) fixture_update();

	return(0);
}



