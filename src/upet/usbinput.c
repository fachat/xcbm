/*
 * Input for the emulated USB keyboard and mouse
 *
 * With a USB keyboard (-U kbd), all keys go there, and the PET keyboard
 * matrix does not see them. With a USB mouse (-U mouse), a click into the
 * window captures the mouse.
 *
 * In the display window (positions as on a US keyboard):
 *	Ctrl-Alt-U	switch the keys between USB and PET keyboard
 *	Ctrl-Alt-G	capture / release the mouse
 *	Ctrl-Alt-D	disconnect / connect the USB port
 * 'u' and 'd' are also in the emulator menu (Ctrl-P).
 */

#include <curses.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "config.h"
#include "keys.h"
#include "sdlkeys.h"
#include "graphlib.h"
#include "max3421e.h"
#include "usbdev.h"
#include "usbinput.h"

#define	USB_INT_MASK	0x08

/* HID key codes, which are the same as the SDL scancodes */
#define	HID_D		7
#define	HID_G		10
#define	HID_U		24
#define	HID_LCTRL	224
#define	HID_LSHIFT	225
#define	HID_LALT	226
#define	HID_RCTRL	228
#define	HID_RSHIFT	229
#define	HID_RALT	230
#define	HID_LAST	231

static int have_kbd, have_mouse;
static int keys_to_usb;
static int captured;
static int buttons;
static unsigned int ctrl_down, alt_down;	/* bit 0 = left, 1 = right */
static int hotkey_down[HID_LAST + 1];

static void switch_keys(void) {
	if (!have_kbd) return;
	/* nothing must stay pressed on the side that is left */
	usbhid_release_all();
	upet_sdl_key_event(0, -1, 0);
	keys_to_usb = !keys_to_usb;
	logout(0, "keys go to the %s keyboard", keys_to_usb ? "USB" : "PET");
}

static void capture_mouse(int flag) {
	if (!have_mouse || flag == captured) return;
	if (graphlib_capture_mouse(flag)) return;
	captured = flag;
	buttons = 0;
	usbhid_mouse_buttons(0);
}

static void switch_plug(void) {
	usb_set_plugged(!usb_is_plugged());
	logout(0, "USB port %s", usb_is_plugged() ? "connected" : "disconnected");
}

void usb_input_key_event(int keycode, int scancode, int pressed) {
	unsigned int bit;

	if (scancode < 0) {
		if (scancode == -1) {
			/* focus lost */
			ctrl_down = alt_down = 0;
			memset(hotkey_down, 0, sizeof(hotkey_down));
			usbhid_release_all();
			capture_mouse(0);
		}
		upet_sdl_key_event(keycode, scancode, pressed);
		return;
	}
	if (scancode <= HID_LAST && hotkey_down[scancode]) {
		/* neither side has seen the key being pressed */
		if (!pressed) hotkey_down[scancode] = 0;
		return;
	}
	if (scancode == HID_LCTRL || scancode == HID_RCTRL) {
		bit = scancode == HID_LCTRL ? 1 : 2;
		ctrl_down = pressed ? ctrl_down | bit : ctrl_down & ~bit;
	} else if (scancode == HID_LALT || scancode == HID_RALT) {
		bit = scancode == HID_LALT ? 1 : 2;
		alt_down = pressed ? alt_down | bit : alt_down & ~bit;
	} else if (pressed == 1 && ctrl_down && alt_down && usb_num_devices() &&
	    (scancode == HID_U || scancode == HID_G || scancode == HID_D)) {
		hotkey_down[scancode] = 1;
		if (scancode == HID_U) switch_keys();
		else if (scancode == HID_G) capture_mouse(!captured);
		else switch_plug();
		return;
	}
	if (!keys_to_usb) {
		upet_sdl_key_event(keycode, scancode, pressed);
	} else if (pressed != 2) {
		/* a USB keyboard does not repeat keys, the driver has to */
		usbhid_key(scancode, pressed);
	}
}

void usb_input_text_event(const char *text) {
	if (!keys_to_usb) upet_sdl_text_event(text);
}

void usb_input_mouse_event(int type, int a, int b) {
	/* bits in the report: left, right, middle */
	static const int bits[4] = { 0, 1, 4, 2 };
	int bit;

	if (!have_mouse) return;
	if (!captured) {
		/* this click only captures the mouse */
		if (type == GRAPHLIB_MOUSE_BUTTON && b) capture_mouse(1);
		return;
	}
	switch (type) {
	case GRAPHLIB_MOUSE_MOVE:
		usbhid_mouse_move(a, b, 0);
		break;
	case GRAPHLIB_MOUSE_WHEEL:
		usbhid_mouse_move(0, 0, b);
		break;
	case GRAPHLIB_MOUSE_BUTTON:
		bit = (a >= 1 && a <= 3) ? bits[a] : 0;
		buttons = b ? buttons | bit : buttons & ~bit;
		usbhid_mouse_buttons(buttons);
		break;
	}
}

/* ------------------------------------------------------------------- */
/* characters from the terminal, for the US layout the driver assumes */

static void type_key(int usage, int mod) {
	if (mod) usbhid_key(mod, 1);
	usbhid_key(usage, 1);
	usbhid_key(usage, 0);
	if (mod) usbhid_key(mod, 0);
}

int usb_input_char(int key) {
	static const char plain[] = "1234567890\r\033\b\t -=[]\\\\;'`,./";
	static const char shifted[] = "!@#$%^&*()\r\033\b\t _+{}||:\"~<>?";
	const char *p;

	if (!keys_to_usb) return 0;

	if (key >= 'a' && key <= 'z') type_key(key - 'a' + 4, 0);
	else if (key >= 'A' && key <= 'Z') type_key(key - 'A' + 4, HID_LSHIFT);
	else if (key == '\n') type_key(40, 0);
	else if (key == 127) type_key(42, 0);
	else if (key > 0 && key < 127 && (p = strchr(plain, key))) type_key(p - plain + 30, 0);
	else if (key > 0 && key < 127 && (p = strchr(shifted, key))) type_key(p - shifted + 30, HID_LSHIFT);
	else if (key > 0 && key <= 26) type_key(key - 1 + 4, HID_LCTRL);
	else switch (key) {
	case KEY_UP: type_key(82, 0); break;
	case KEY_DOWN: type_key(81, 0); break;
	case KEY_LEFT: type_key(80, 0); break;
	case KEY_RIGHT: type_key(79, 0); break;
	case KEY_HOME: type_key(74, 0); break;
	case KEY_SHOME: type_key(74, HID_LSHIFT); break;
	case KEY_IC: type_key(73, 0); break;
	case KEY_DC: type_key(76, 0); break;
	case KEY_BACKSPACE: type_key(42, 0); break;
	case KEY_ENTER: type_key(88, 0); break;
	default: logout(0, "USB keyboard: no key for %d", key);
	}
	return 1;
}

/* ------------------------------------------------------------------- */

static void usb_irq(int active) {
	cpu_set_irq(USB_INT_MASK, active);
}

static int cmd_keys(int arg) {
	switch_keys();
	return CFG_STAY;
}

static const char *value_keys(int arg) {
	return keys_to_usb ? "USB" : "PET";
}

static int cmd_plug(int arg) {
	switch_plug();
	return CFG_STAY;
}

static const char *value_plug(int arg) {
	return usb_is_plugged() ? "connected" : "disconnected";
}

static cfgmode_t cmds[] = {
	{ "u", cmd_keys, "Keys go to the USB (-U kbd) or the PET keyboard", value_keys },
	{ "d", cmd_plug, "USB port", value_plug },
	{ NULL }
};

void usb_input_init(BUS *bus, int have_display) {
	/* the devices are static, so asking for them again does no harm */
	int i, num = usb_num_devices();

	have_kbd = have_mouse = 0;
	for (i = 0; i < num; i++) {
		if (usb_device(i) == usbhid_keyboard()) have_kbd = 1;
		if (usb_device(i) == usbhid_mouse()) have_mouse = 1;
	}
	keys_to_usb = have_kbd;

	max3421e_init(&bus->actx, usb_irq);
	key_set_char_hook(usb_input_char);
	if (num) config_register_cmds(cmds);
	if (have_display) {
		graphlib_set_key_callback(usb_input_key_event);
		graphlib_set_text_callback(usb_input_text_event);
		if (have_mouse) graphlib_set_mouse_callback(usb_input_mouse_event);
	}
}
