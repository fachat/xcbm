#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "keys.h"
#include "sdlkeys.h"
#include "graphlib.c"

char *logout_x(const char *file, int line, int priority, char *format, ...) { return NULL; }
int esc_getch(void) { return -1; }
int stop_ack_flag(void) { return 0; }

static SDL2_Event events[256];
static int event_count, event_next;

static int poll_event(SDL2_Event *event)
{
	if (event_next == event_count) return 0;
	*event = events[event_next++];
	return 1;
}

static void push_key(int type, int repeat)
{
	SDL2_Event *event = &events[event_count++];
	memset(event, 0, sizeof(*event));
	event->type = type;
	event->key.keysym.sym = 'a';
	event->key.keysym.scancode = 4;
	event->key.repeat = repeat;
}

static void push_text(const char *text)
{
	SDL2_Event *event = &events[event_count++];
	memset(event, 0, sizeof(*event));
	event->type = SDL2_TEXTINPUT;
	strcpy(event->text.text, text);
}

static void pump(void)
{
	assert(graphlib_poll_events() == 0);
	event_count = event_next = 0;
}

int main(void)
{
	BUS bus;
	int i;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "SDL keyboard");
	key_init(&bus);
	advance_clock(&bus.actx, 1);
	g_sdl_handle = &bus;
	g_sdl.PollEvent = poll_event;
	graphlib_set_key_callback(upet_sdl_key_event);
	graphlib_set_text_callback(upet_sdl_text_event);

	push_key(SDL2_KEYDOWN, 0);
	push_text("a");
	pump();
	advance_clock(&bus.actx, KEY_INTERVAL);
	assert(key_read_cols(4) == 0xfe);
	advance_clock(&bus.actx, KEY_INTERVAL);
	for (i = 0; i < 50; i++) {
		push_key(SDL2_KEYDOWN, 1);
		push_text("a");
	}
	pump();
	advance_clock(&bus.actx, KEY_INTERVAL);
	assert(key_read_cols(4) == 0xfe);
	/* SDL may deliver the repeat keydown and its text in separate polls. */
	push_key(SDL2_KEYDOWN, 1);
	pump();
	push_text("a");
	pump();
	for (i = 0; i < 50; i++) {
		push_key(SDL2_KEYDOWN, 1);
		push_text("a");
	}
	push_text("b");
	push_key(SDL2_KEYUP, 0);
	pump();
	advance_clock(&bus.actx, 4000);	/* next scan */
	assert(key_read_cols(4) == 0xff);
	advance_clock(&bus.actx, KEY_INTERVAL);
	assert(key_read_cols(6) == 0xfb);
	advance_clock(&bus.actx, KEY_INTERVAL);
	for (i = 0; i < 10; i++) {
		assert(key_read_cols(4) == 0xff && key_read_cols(6) == 0xff);
		advance_clock(&bus.actx, KEY_INTERVAL);
	}
	puts("SDL repeat event integration passed");
	return 0;
}
