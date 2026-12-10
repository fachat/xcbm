#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "keys.h"
#include "sdlkeys.h"

/* SDL keycodes for non-printing keys encode their SDL scancode. */
#define SDL_SPECIAL(scan) (0x40000000 | (scan))

static int shift_left, shift_right, ctrl_left, ctrl_right;
static int digits[10];

static void update_digits(void) {
	static const char shifted[] = ")!@#$%^&*(";
	int i;
	for (i = 0; i < 10; i++) {
		if (digits[i]) {
			int key = digits[i];
			if (shift_left || shift_right) key = shifted[key - '0'];
			key_host_digit_event(i + 30, key, ctrl_left || ctrl_right, 1);
		}
	}
}

void upet_sdl_key_event(int keycode, int scancode, int pressed) {
	int key = -1;
	if (scancode == -1) {
		int i;
		shift_left = shift_right = ctrl_left = ctrl_right = 0;
		for (i = 0; i < 10; i++) digits[i] = 0;
		key_host_release_all();
		return;
	}
	if (scancode >= 30 && scancode <= 39) {
		int i = scancode - 30;
		if (pressed && keycode >= '0' && keycode <= '9') {
			digits[i] = keycode;
			update_digits();
			return;
		} else if (!pressed && digits[i]) {
			digits[i] = 0;
			key_host_digit_event(scancode, 0, 0, 0);
			return;
		}
	}
	if (scancode == 224 || scancode == 228) {
		if (scancode == 224) ctrl_left = pressed;
		else ctrl_right = pressed;
		update_digits();
		return;
	}
	if (scancode == 225 || scancode == 229) {
		if (scancode == 225) shift_left = pressed;
		else shift_right = pressed;
		update_digits();
	}
	if (!pressed) {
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
	if (key >= 0)
		key_host_event(scancode, key, 1);
}
