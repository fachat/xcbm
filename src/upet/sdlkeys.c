#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "keys.h"
#include "sdlkeys.h"

/* SDL keycodes for non-printing keys encode their SDL scancode. */
#define SDL_SPECIAL(scan) (0x40000000 | (scan))

static int shift_left, shift_right, ctrl_left, ctrl_right, alt_left, alt_right;
static int pending_key[512], fallback_digits[10];
static int last_key = -1;
static int repeat_text_slot = -1;

static void update_fallback_digits(void) {
	static const char shifted[] = ")!@#$%^&*(";
	int i;
	for (i = 0; i < 10; i++) {
		int key = fallback_digits[i];
		if (!key) continue;
		if (shift_left || shift_right) key = shifted[key - '0'];
		key_host_digit_event(i + 30, key,
			(ctrl_left || ctrl_right) && !(alt_left || alt_right), 1);
	}
}

static void flush_key(int slot) {
	if (!pending_key[slot]) return;
	if (slot >= 30 && slot <= 39 &&
	    pending_key[slot] >= '0' && pending_key[slot] <= '9') {
		fallback_digits[slot - 30] = pending_key[slot];
		update_fallback_digits();
	} else {
		key_host_event(slot, pending_key[slot], 1);
	}
	pending_key[slot] = 0;
	if (last_key == slot) last_key = -1;
}

static void flush_keys(void) {
	int i;
	for (i = 0; i < 512; i++) flush_key(i);
	last_key = -1;
}

void upet_sdl_text_event(const char *text) {
	const unsigned char *p = (const unsigned char *)text;
	int shifted = (ctrl_left || ctrl_right) && !(alt_left || alt_right);
	int repeat_slot = repeat_text_slot;
	int key_slot = last_key;
	repeat_text_slot = -1;
	if (repeat_slot < 0 && key_slot >= 30 && key_slot <= 39 &&
	    (shift_left || shift_right) && key_menu_digits()) {
		/* boot menu: Shift with a digit key is PET shift + digit,
		   whatever character the host layout makes of it */
		key_host_text_hold("1234567890"[key_slot - 30], 1, key_slot);
		pending_key[key_slot] = 0;
		last_key = -1;
		return;
	}
	/* the key is already down, so a repeat by the host is not needed */
	if (repeat_slot >= 0 && key_host_is_held(repeat_slot)) return;
	if (repeat_slot < 0) {
		if (last_key >= 0) pending_key[last_key] = 0;
		last_key = -1;
	}
	while (*p) {
		if (*p >= 32 && *p <= 126) {
			if (repeat_slot >= 0)
				key_host_text_repeat(*p, shifted, repeat_slot);
			else if (key_slot >= 0 && !p[1])
				key_host_text_hold(*p, shifted, key_slot);
			else
				key_host_text(*p, shifted);
		} else if (*p >= 128 && (*p & 0xc0) != 0x80) {
			logout(0, "SDL keyboard: non-ASCII text is not supported");
		}
		p++;
	}
}

void upet_sdl_key_event(int keycode, int scancode, int pressed) {
	int key = -1;
	if (scancode == -2) {
		flush_keys();
		return;
	}
	if (scancode == -1) {
		int i;
		shift_left = shift_right = ctrl_left = ctrl_right = alt_left = alt_right = 0;
		for (i = 0; i < 512; i++) pending_key[i] = 0;
		for (i = 0; i < 10; i++) fallback_digits[i] = 0;
		last_key = -1;
		repeat_text_slot = -1;
		key_host_release_all();
		return;
	}
	if (scancode < 0 || scancode >= 511) return;
	if (pressed == 2) {
		repeat_text_slot = (keycode >= 32 && keycode < 127) ||
			(scancode >= 84 && scancode <= 99) ? scancode : -1;
		key_host_repeat(scancode);
		return;
	}
	if (pressed || repeat_text_slot == scancode) repeat_text_slot = -1;
	if (scancode == 224 || scancode == 228) {
		if (scancode == 224) ctrl_left = pressed;
		else ctrl_right = pressed;
		update_fallback_digits();
		return;
	}
	if (scancode == 226 || scancode == 230) {
		if (scancode == 226) alt_left = pressed;
		else alt_right = pressed;
		update_fallback_digits();
		return;
	}
	if (scancode == 225 || scancode == 229) {
		if (scancode == 225) shift_left = pressed;
		else shift_right = pressed;
		update_fallback_digits();
	}
	if (!pressed) {
		key_host_cancel_repeat(scancode);
		flush_key(scancode);
		if (scancode >= 30 && scancode <= 39)
			fallback_digits[scancode - 30] = 0;
		key_host_event(scancode, 0, 0);
		return;
	}
	if (keycode >= 32 && keycode < 127)
		key = keycode;
	switch (keycode) {
	case 13: case SDL_SPECIAL(88): key = 13; break;
	case 8: key = KEY_HOST_BACKSPACE; break;
	case 127: key = KEY_HOST_DELETE; break;
	case 27: case SDL_SPECIAL(77): key = KEY_HOST_STOP; break;
	case SDL_SPECIAL(74): key = KEY_HOST_HOME; break;
	case SDL_SPECIAL(73): key = KEY_HOST_INSERT; break;
	case SDL_SPECIAL(79): key = KEY_HOST_RIGHT; break;
	case SDL_SPECIAL(80): key = KEY_HOST_LEFT; break;
	case SDL_SPECIAL(81): key = KEY_HOST_DOWN; break;
	case SDL_SPECIAL(82): key = KEY_HOST_UP; break;
	case SDL_SPECIAL(225): key = KEY_HOST_SHIFT_LEFT; break;
	case SDL_SPECIAL(229): key = KEY_HOST_SHIFT_RIGHT; break;
	case SDL_SPECIAL(84): key = '/'; break;
	case SDL_SPECIAL(85): key = '*'; break;
	case SDL_SPECIAL(86): key = '-'; break;
	case SDL_SPECIAL(87): key = '+'; break;
	case SDL_SPECIAL(89): key = '1'; break;
	case SDL_SPECIAL(90): key = '2'; break;
	case SDL_SPECIAL(91): key = '3'; break;
	case SDL_SPECIAL(92): key = '4'; break;
	case SDL_SPECIAL(93): key = '5'; break;
	case SDL_SPECIAL(94): key = '6'; break;
	case SDL_SPECIAL(95): key = '7'; break;
	case SDL_SPECIAL(96): key = '8'; break;
	case SDL_SPECIAL(97): key = '9'; break;
	case SDL_SPECIAL(98): key = '0'; break;
	case SDL_SPECIAL(99): key = '.'; break;
	}
	if (key >= 32 && key < 127) {
		pending_key[scancode] = key;
		last_key = scancode;
	} else if (key == KEY_HOST_SHIFT_LEFT || key == KEY_HOST_SHIFT_RIGHT) {
		key_host_event(scancode, key, 1);
	} else if (key >= 0) {
		key_host_press(scancode, key);
	}
}
