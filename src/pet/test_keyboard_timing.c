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

static void tick(BUS *bus) { advance_clock(&bus->actx, 20000); }

static void check_guest_scans(int offset)
{
	BUS bus;
	int i, last = 0, presses = 0, releases = 0;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard scan");
	key_init(&bus);
	terminal_input = "aaa";
	advance_clock(&bus.actx, offset);
	for (i = 0; i < 10; i++) {
		int down;
		down = key_read_cols(4) == 0xfe;
		if (down && !last) presses++;
		if (!down && last) releases++;
		last = down;
		advance_clock(&bus.actx, 16667);
	}
	assert(presses == 3 && releases == 3);
}

int main(void)
{
	BUS bus;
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

	/* Queued SDL text advances every 40 ms, including repeated keys. */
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
	check_guest_scans(1);
	check_guest_scans(8300);
	check_guest_scans(16600);
	puts("PET keyboard timing tests passed");
	return 0;
}
