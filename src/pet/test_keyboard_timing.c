#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "keys.h"
#include "sdlkeys.h"

static const char *terminal_input;
char *logout_x(const char *file, int line, int priority, char *format, ...) { return NULL; }
int stop_ack_flag(void) { return 0; }
int esc_getch(void)
{
	if (!terminal_input || !*terminal_input) return -1;
	return *terminal_input++;
}

static void tick(BUS *bus) { advance_clock(&bus->actx, KEY_INTERVAL); }

static void check_guest_scans(int offset, int interval)
{
	BUS bus;
	int i, last = 0, presses = 0, releases = 0;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard scan");
	key_init(&bus);
	terminal_input = "aaa";
	advance_clock(&bus.actx, 1);
	advance_clock(&bus.actx, offset);
	for (i = 0; i < 12; i++) {
		int down;
		down = key_read_cols(4) == 0xfe;
		if (down && !last) presses++;
		if (!down && last) releases++;
		last = down;
		advance_clock(&bus.actx, interval);
	}
	assert(presses == 3 && releases == 3);
}

/* the scan of the ROM: from row 0 to 9. Returns the number of the key (not shift), or -1 */
static int scan_matrix(BUS *bus, int *shift)
{
	int row, col, key = -1;
	*shift = 0;
	for (row = 0; row < 10; row++) {
		uchar cols = key_read_cols(row);
		for (col = 0; col < 8; col++) {
			if (cols & (1 << col)) continue;
			if (row == 8 && (col == 0 || col == 5)) *shift = 1;
			else key = row * 8 + col;
		}
		advance_clock(&bus->actx, 150);
	}
	return key;
}

/*
 * "!", "$", "(" and "*" typed with the host Shift key held, and "]", which needs the PET shift
 * key. At 50 Hz, the scans always have the same offset to the changes of the matrix
 */
static void check_shifted_text(int offset, int interval)
{
	static const struct { char ch; int key, shift; } text[] = {
		{ '!', 0, 0 }, { '$', 9, 0 }, { '(', 4, 0 }, { '*', 47, 0 }, { ']', 52, 1 }
	};
	BUS bus;
	unsigned int i;
	int n, shift;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "shifted text");
	key_init(&bus);
	terminal_input = "";
	advance_clock(&bus.actx, 1);
	advance_clock(&bus.actx, offset);
	upet_sdl_key_event(0x400000e1, 225, 1);
	for (i = 0; i < sizeof(text) / sizeof(text[0]); i++) {
		char buf[2] = { text[i].ch, 0 };
		int last = -1, seen = 0;
		upet_sdl_text_event(buf);
		for (n = 0; n < 6; n++) {
			int key = scan_matrix(&bus, &shift);
			if (key >= 0 && key != last) {
				assert(key == text[i].key && shift == text[i].shift);
				seen++;
			}
			last = key;
			advance_clock(&bus.actx, interval - 1500);
		}
		assert(seen == 1);
	}
	upet_sdl_key_event(0x400000e1, 225, 0);
}

static void check_terminal_repeat(void)
{
	BUS bus;
	int i;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "terminal repeat");
	key_init(&bus);
	for (i = 0; i < 80; i++) {
		terminal_input = "a";
		tick(&bus);
	}
	terminal_input = "";
	tick(&bus);
	tick(&bus);
	tick(&bus);
	for (i = 0; i < 10; i++) {
		assert(key_read_cols(4) == 0xff);
		tick(&bus);
	}

	for (i = 0; i < 80; i++) {
		terminal_input = "a";
		tick(&bus);
	}
	terminal_input = "b";
	tick(&bus);
	if (key_read_cols(6) == 0xff) tick(&bus);
	assert(key_read_cols(4) == 0xff && key_read_cols(6) == 0xfb);
	tick(&bus);
	assert(key_read_cols(6) == 0xff);
}

static int is_down(BUS *bus, int row, int cols)
{
	advance_clock(&bus->actx, 4000);	/* next scan */
	return key_read_cols(row) == cols;
}

#define	KEY_A	4, 0xfe
#define	KEY_B	6, 0xfb
#define	NONE_A	4, 0xff
#define	NONE_B	6, 0xff

/* a key with a character stays down as long as the host key, whatever the host repeats */
static void check_sdl_hold(void)
{
	BUS bus;
	int i;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "SDL hold");
	key_init(&bus);
	terminal_input = "";
	advance_clock(&bus.actx, 1);
	upet_sdl_key_event('a', 4, 1);
	upet_sdl_text_event("a");
	tick(&bus);
	for (i = 0; i < 300; i++) {
		assert(is_down(&bus, KEY_A));
		if (i > 100) {
			upet_sdl_key_event('a', 4, 2);
			upet_sdl_text_event("a");
		}
	}
	/* another key at the same time: both are down, e.g. to move and fire */
	upet_sdl_key_event('b', 5, 1);
	upet_sdl_text_event("b");
	tick(&bus);
	tick(&bus);
	for (i = 0; i < 100; i++)
		assert(is_down(&bus, KEY_A) && is_down(&bus, KEY_B));
	upet_sdl_key_event('b', 5, 0);
	assert(is_down(&bus, NONE_B) && is_down(&bus, KEY_A));
	upet_sdl_key_event('a', 4, 0);
	for (i = 0; i < 50; i++)
		assert(is_down(&bus, NONE_A) && is_down(&bus, NONE_B));

	/* A quick tap must survive its release. */
	upet_sdl_key_event('a', 4, 1);
	upet_sdl_text_event("a");
	upet_sdl_key_event('a', 4, 0);
	tick(&bus);
	assert(is_down(&bus, KEY_A));
	tick(&bus);
	assert(is_down(&bus, NONE_A));

	/* focus lost while a key is down */
	upet_sdl_key_event('a', 4, 1);
	upet_sdl_text_event("a");
	tick(&bus);
	tick(&bus);
	assert(is_down(&bus, KEY_A));
	upet_sdl_key_event(0, -1, 0);
	assert(is_down(&bus, NONE_A));
	tick(&bus);
	assert(is_down(&bus, NONE_A));
}

/*
 * Fast typing: each key is pressed before the last one is released. The ROM, which handles
 * one key at a time, must get each character once, in the right order.
 */
static void check_fast_typing(int offset, int interval)
{
	static const char text[] = "bacazaeaba";
	static const int code[26] = { ['a'-'a'] = 32, ['b'-'a'] = 50, ['c'-'a'] = 49,
		['e'-'a'] = 17, ['z'-'a'] = 48 };
	BUS bus;
	int t, next = 0, last = -1, got = 0, shift, n = sizeof(text) - 1;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "fast typing");
	key_init(&bus);
	terminal_input = "";
	advance_clock(&bus.actx, 1);
	advance_clock(&bus.actx, offset);
	for (t = 0; t < 2000; t++) {		/* ms */
		/* a key every 110 ms, down for 150 ms */
		if (t % 110 == 0 && t / 110 < n) {
			char buf[2] = { text[t / 110], 0 };
			upet_sdl_key_event(buf[0], 4 + t / 110, 1);
			upet_sdl_text_event(buf);
		}
		if (t >= 150 && (t - 150) % 110 == 0 && (t - 150) / 110 < n)
			upet_sdl_key_event(text[(t - 150) / 110], 4 + (t - 150) / 110, 0);
		if (t * 1000 >= next) {
			int key = scan_matrix(&bus, &shift);
			if (key != last && key >= 0) {
				assert(got < n && key == code[text[got] - 'a']);
				got++;
			}
			last = key;
			next += interval;
			t++;		/* 1.5 ms for the scan */
			if (t % 110 == 0 || (t >= 150 && (t - 150) % 110 == 0)) t--;
		}
		advance_clock(&bus.actx, 1000);
	}
	assert(got == n);
}

/* RETURN and cursor up, pressed while characters still wait */
static void check_order(void)
{
	static const struct { int row, cols, shift; } want[] = {
		{ KEY_A, 0xff }, { KEY_B, 0xff }, { 6, 0xdf, 0xff }, { 1, 0xbf, 0xfe }, { KEY_A, 0xff }
	};
	BUS bus;
	unsigned int i;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "order");
	key_init(&bus);
	terminal_input = "";
	advance_clock(&bus.actx, 1);
	upet_sdl_text_event("ab");
	upet_sdl_key_event(13, 40, 1);
	upet_sdl_key_event(13, 40, 0);
	upet_sdl_key_event(0x40000052, 82, 1);
	upet_sdl_key_event(0x40000052, 82, 0);
	upet_sdl_text_event("a");
	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		tick(&bus);
		assert(key_read_cols(want[i].row) == want[i].cols);
		assert(key_read_cols(8) == want[i].shift);
		tick(&bus);
		assert(key_read_cols(want[i].row) == 0xff && key_read_cols(8) == 0xff);
	}
	/* without text before it, it is down at once, and as long as the host key */
	upet_sdl_key_event(13, 40, 1);
	assert(is_down(&bus, 6, 0xdf));
	for (i = 0; i < 30; i++) {
		tick(&bus);
		assert(key_read_cols(6) == 0xdf);
	}
	upet_sdl_key_event(13, 40, 0);
	assert(is_down(&bus, 6, 0xff));
}

/* count how often the ROM sees a new key in 1 s, with a repeat of the host every 33 ms */
static int count_repeats(int mode, int keycode, int scancode, const char *text, int interval)
{
	BUS bus;
	int t, next = 0, last = -1, count = 0, shift;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "repeat");
	key_init(&bus);
	terminal_input = "";
	advance_clock(&bus.actx, 1);
	key_set_repeat(mode);
	upet_sdl_key_event(keycode, scancode, 1);
	if (*text) upet_sdl_text_event(text);
	for (t = 0; t < 1000; t++) {
		if (t >= 200 && t % 33 == 0) {
			upet_sdl_key_event(keycode, scancode, 2);
			if (*text) upet_sdl_text_event(text);
		}
		if (t * 1000 >= next) {
			int key = scan_matrix(&bus, &shift);
			if (key != last && key >= 0) count++;
			last = key;
			next += interval;
		} else if (t > 100 && t * 1000 < next - interval / 2) {
			/* for a game that only reads one row, the key never goes up */
			if (*text) assert(key_read_cols(4) == 0xfe);
		}
		advance_clock(&bus.actx, 1000);
	}
	upet_sdl_key_event(keycode, scancode, 0);
	tick(&bus);
	tick(&bus);
	assert(scan_matrix(&bus, &shift) < 0 && !shift);
	key_set_repeat(KEY_REPEAT_OFF);
	return count;
}

static void check_repeat_modes(int interval)
{
	int n;
	assert(count_repeats(KEY_REPEAT_OFF, 'a', 4, "a", interval) == 1);
	assert(count_repeats(KEY_REPEAT_OFF, 0x40000050, 80, "", interval) == 1);
	assert(count_repeats(KEY_REPEAT_CURSOR, 'a', 4, "a", interval) == 1);
	assert(count_repeats(KEY_REPEAT_CURSOR, 13, 40, "", interval) == 1);
	n = count_repeats(KEY_REPEAT_CURSOR, 0x40000050, 80, "", interval);
	assert(n >= 10 && n <= 20);
	n = count_repeats(KEY_REPEAT_ALL, 0x40000050, 80, "", interval);
	assert(n >= 10 && n <= 20);
	n = count_repeats(KEY_REPEAT_ALL, 'a', 4, "a", interval);
	assert(n >= 10 && n <= 20);
	n = count_repeats(KEY_REPEAT_ALL, 8, 42, "", interval);
	assert(n >= 10 && n <= 20);
	/* Shift alone */
	assert(count_repeats(KEY_REPEAT_ALL, 0x400000e1, 225, "", interval) == 0);
}

int main(void)
{
	BUS bus;
	int i;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard");
	key_init(&bus);

	/* A PET scan every 1/60 second sees both a press and a release. */
	terminal_input = "aa";
	advance_clock(&bus.actx, 1);
	assert(key_read_cols(4) == 0xfe);
	tick(&bus);
	assert(key_read_cols(4) == 0xff);
	tick(&bus);
	assert(key_read_cols(4) == 0xfe);
	tick(&bus);
	assert(key_read_cols(4) == 0xff);

	/* Queued SDL text advances every 50 ms, including repeated keys. */
	upet_sdl_text_event("aab");
	tick(&bus);
	assert(key_read_cols(4) == 0xfe);
	tick(&bus);
	assert(key_read_cols(4) == 0xff);
	tick(&bus);
	assert(key_read_cols(4) == 0xfe);
	tick(&bus);
	assert(key_read_cols(4) == 0xff);
	tick(&bus);
	assert(key_read_cols(6) == 0xfb);
	tick(&bus);
	assert(key_read_cols(6) == 0xff);
	for (i = 0; i < KEY_INTERVAL; i += 100) {
		check_guest_scans(i, 16667);	/* 60 Hz */
		check_guest_scans(i, 20000);	/* 50 Hz */
		check_shifted_text(i, 16667);
		check_shifted_text(i, 20000);
	}
	check_terminal_repeat();
	check_sdl_hold();
	check_order();
	check_repeat_modes(16667);
	check_repeat_modes(20000);
	for (i = 0; i < KEY_INTERVAL; i += 1000) {
		check_fast_typing(i, 16667);
		check_fast_typing(i, 20000);
	}
	puts("PET keyboard timing tests passed");
	return 0;
}
