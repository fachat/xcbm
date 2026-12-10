#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <SDL2/SDL.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "keys.h"
#include "graphlib.h"
#include "sdlkeys.h"

static int terminal_char = -1;

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
int esc_getch(void) {
	int c = terminal_char;
	terminal_char = -1;
	return c;
}
int stop_ack_flag(void) { return 0; }
void key_irq(scnt adr);

static void push_key(Uint32 type, SDL_Keycode code, SDL_Scancode scan, int repeat) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = type;
	e.key.keysym.sym = code;
	e.key.keysym.scancode = scan;
	e.key.repeat = repeat;
	assert(SDL_PushEvent(&e) == 1);
}

static void pump(void) { assert(graphlib_poll_events() == 0); }

int main(void) {
	BUS bus;
	SDL_Event event;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard test");
	key_init(&bus);
	assert(graphlib_init() == 0);
	graphlib_set_key_callback(upet_sdl_key_event);
	pump();

	push_key(SDL_KEYDOWN, SDLK_a, SDL_SCANCODE_A, 0);
	push_key(SDL_KEYDOWN, SDLK_b, SDL_SCANCODE_B, 0);
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
	pump();
	assert(key_read_cols(4) == 0xfe);
	assert(key_read_cols(6) == 0xfb);
	assert(key_read_cols(8) == 0xfe);
	key_irq(0);
	push_key(SDL_KEYUP, SDLK_a, SDL_SCANCODE_A, 0);
	pump();
	assert(key_read_cols(4) == 0xff && key_read_cols(6) == 0xfb);
	terminal_char = 'c';
	key_irq(0);
	assert(key_read_cols(6) == (0xfb & 0xfd));
	key_irq(0);
	assert(key_read_cols(6) == 0xfb);

	memset(&event, 0, sizeof(event));
	event.type = SDL_WINDOWEVENT;
	event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
	assert(SDL_PushEvent(&event) == 1);
	pump();
	assert(key_read_cols(6) == 0xff && key_read_cols(8) == 0xff);

	/* A tap between polls must remain visible for a keyboard scan. */
	push_key(SDL_KEYDOWN, SDLK_UP, SDL_SCANCODE_UP, 0);
	push_key(SDL_KEYUP, SDLK_UP, SDL_SCANCODE_UP, 0);
	pump();
	assert(key_read_cols(1) == 0xbf && key_read_cols(8) == 0xfe);
	key_irq(0);
	assert(key_read_cols(1) == 0xbf);
	key_irq(0);
	assert(key_read_cols(1) == 0xff && key_read_cols(8) == 0xff);

	push_key(SDL_KEYDOWN, SDLK_a, SDL_SCANCODE_A, 1);
	pump();
	assert(key_read_cols(4) == 0xff);
	push_key(SDL_KEYDOWN, SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE, 0);
	push_key(SDL_KEYDOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, 0);
	pump();
	assert(key_read_cols(1) == 0x7f && key_read_cols(9) == 0xef);

	memset(&event, 0, sizeof(event));
	event.type = SDL_QUIT;
	assert(SDL_PushEvent(&event) == 1);
	assert(graphlib_poll_events() == 1);
	assert(key_read_cols(1) == 0xff && key_read_cols(9) == 0xff);
	graphlib_cleanup();
	puts("SDL keyboard tests passed");
	return 0;
}
