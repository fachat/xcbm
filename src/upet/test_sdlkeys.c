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

/* each access is a new scan of the matrix, which takes up to 4 ms */
static BUS bus;
static uchar read_cols(uchar row) {
	bus.actx.clk += 4000;
	return key_read_cols(row);
}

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

static void lose_focus(void) {
	SDL_Event event;
	memset(&event, 0, sizeof(event));
	event.type = SDL_WINDOWEVENT;
	event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
	assert(SDL_PushEvent(&event) == 1);
	pump();
}

static void test_digit_row(void) {
	static const int codes[] = {'1','2','3','4','5','6','7','8','9','0'};
	static const int digit_rows[] = {6,7,6,4,5,4,2,3,2,8};
	static const int digit_cols[] = {0xbf,0xbf,0x7f,0xbf,0xbf,0x7f,0xbf,0xbf,0x7f,0xbf};
	static const int symbol_rows[] = {0,8,0,1,0,2,0,5,0,1};
	static const int symbol_cols[] = {0xfe,0xfd,0xfd,0xfd,0xfb,0xdf,0xf7,0x7f,0xef,0xef};
	int i, mode, row;
	for (mode = 0; mode < 4; mode++) {
		for (i = 0; i < 10; i++) {
			lose_focus();
			if (mode & 1)
				push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
			if (mode & 2)
				push_key(SDL_KEYDOWN, SDLK_RCTRL, SDL_SCANCODE_RCTRL, 0);
			push_key(SDL_KEYDOWN, codes[i], SDL_SCANCODE_1 + i, 0);
			pump();
			for (row = 0; row < 16; row++) {
				int expected = 0xff;
				if (row == ((mode & 1) ? symbol_rows[i] : digit_rows[i]))
					expected &= (mode & 1) ? symbol_cols[i] : digit_cols[i];
				if ((mode & 2) && row == 8) expected &= 0xfe;
				assert(read_cols(row) == expected);
			}
			key_irq(0);
			push_key(SDL_KEYUP, codes[i], SDL_SCANCODE_1 + i, 0);
			pump();
			assert(read_cols(8) == ((mode & 1) ? 0xfe : 0xff));
		}
	}

	/* Modifier changes while a digit is held immediately remap the matrix. */
	lose_focus();
	push_key(SDL_KEYDOWN, SDLK_1, SDL_SCANCODE_1, 0);
	pump();
	assert(read_cols(6) == 0xbf);
	push_key(SDL_KEYDOWN, SDLK_RSHIFT, SDL_SCANCODE_RSHIFT, 0);
	pump();
	assert(read_cols(6) == 0xff && read_cols(0) == 0xfe);
	assert(read_cols(8) == 0xff);
	push_key(SDL_KEYDOWN, SDLK_LCTRL, SDL_SCANCODE_LCTRL, 0);
	pump();
	assert(read_cols(0) == 0xfe && read_cols(8) == 0xfe);
	push_key(SDL_KEYUP, SDLK_RSHIFT, SDL_SCANCODE_RSHIFT, 0);
	pump();
	assert(read_cols(0) == 0xff && read_cols(6) == 0xbf);
	assert(read_cols(8) == 0xfe);
	lose_focus();

	/* A short shifted digit tap keeps its translation until sampled. */
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
	push_key(SDL_KEYDOWN, SDLK_1, SDL_SCANCODE_1, 0);
	push_key(SDL_KEYUP, SDLK_1, SDL_SCANCODE_1, 0);
	push_key(SDL_KEYUP, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
	pump();
	assert(read_cols(0) == 0xfe && read_cols(8) == 0xff);
	key_irq(0);
	key_irq(0);
	assert(read_cols(0) == 0xff && read_cols(8) == 0xff);
}

int main(void) {
	SDL_Event event;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard test");
	key_init(&bus);
	assert(graphlib_init() == 0);
	graphlib_set_key_callback(upet_sdl_key_event);
	pump();

	test_digit_row();
	lose_focus();

	push_key(SDL_KEYDOWN, SDLK_a, SDL_SCANCODE_A, 0);
	push_key(SDL_KEYDOWN, SDLK_b, SDL_SCANCODE_B, 0);
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
	pump();
	assert(read_cols(4) == 0xfe);
	assert(read_cols(6) == 0xfb);
	assert(read_cols(8) == 0xfe);
	key_irq(0);
	push_key(SDL_KEYUP, SDLK_a, SDL_SCANCODE_A, 0);
	pump();
	assert(read_cols(4) == 0xff && read_cols(6) == 0xfb);
	terminal_char = 'c';
	key_irq(0);
	assert(read_cols(6) == (0xfb & 0xfd));
	key_irq(0);
	assert(read_cols(6) == 0xfb);

	memset(&event, 0, sizeof(event));
	event.type = SDL_WINDOWEVENT;
	event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
	assert(SDL_PushEvent(&event) == 1);
	pump();
	assert(read_cols(6) == 0xff && read_cols(8) == 0xff);

	/* A tap between polls must remain visible for a keyboard scan. */
	push_key(SDL_KEYDOWN, SDLK_UP, SDL_SCANCODE_UP, 0);
	push_key(SDL_KEYUP, SDLK_UP, SDL_SCANCODE_UP, 0);
	pump();
	assert(read_cols(1) == 0xbf && read_cols(8) == 0xfe);
	key_irq(0);
	assert(read_cols(1) == 0xbf);
	key_irq(0);
	assert(read_cols(1) == 0xff && read_cols(8) == 0xff);

	push_key(SDL_KEYDOWN, SDLK_a, SDL_SCANCODE_A, 1);
	pump();
	assert(read_cols(4) == 0xff);
	push_key(SDL_KEYDOWN, SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE, 0);
	push_key(SDL_KEYDOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, 0);
	pump();
	assert(read_cols(1) == 0x7f && read_cols(9) == 0xef);

	memset(&event, 0, sizeof(event));
	event.type = SDL_QUIT;
	assert(SDL_PushEvent(&event) == 1);
	assert(graphlib_poll_events() == 1);
	assert(read_cols(1) == 0xff && read_cols(9) == 0xff);
	graphlib_cleanup();
	puts("SDL keyboard tests passed");
	return 0;
}
