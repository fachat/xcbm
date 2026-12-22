#include <assert.h>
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

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
static int terminal_char = -1;
int esc_getch(void) {
	int c = terminal_char;
	terminal_char = -1;
	return c;
}
int stop_ack_flag(void) { return 0; }
static int menu;
static int in_menu(void) { return menu; }
void key_irq(scnt adr);

static void push_key(Uint32 type, SDL_Keycode key, SDL_Scancode scan) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = type;
	e.key.keysym.sym = key;
	e.key.keysym.scancode = scan;
	assert(SDL_PushEvent(&e) == 1);
}

static void push_text(const char *text) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = SDL_TEXTINPUT;
	assert(strlen(text) < sizeof(e.text.text));
	strcpy(e.text.text, text);
	assert(SDL_PushEvent(&e) == 1);
}

static void pump(void) { assert(graphlib_poll_events() == 0); }

static void lose_focus(void) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = SDL_WINDOWEVENT;
	e.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
	assert(SDL_PushEvent(&e) == 1);
	pump();
}

int main(void) {
	BUS bus;
	memset(&bus, 0, sizeof(bus));
	alarm_context_init(&bus.actx, "keyboard test");
	key_init(&bus);
	assert(graphlib_init() == 0);
	graphlib_set_key_callback(upet_sdl_key_event);
	graphlib_set_text_callback(upet_sdl_text_event);
	pump();

	/* Both input paths must distinguish the PET minus and slash keys. */
	terminal_char = '-';
	key_irq(0);
	assert(key_read_cols(8) == 0x7f && key_read_cols(3) == 0xff);
	terminal_char = '/';
	key_irq(0);
	assert(key_read_cols(3) == 0xff && key_read_cols(8) == 0xff);
	key_irq(0);
	assert(key_read_cols(3) == 0x7f && key_read_cols(8) == 0xff);
	key_irq(0);
	assert(key_read_cols(3) == 0xff && key_read_cols(8) == 0xff);
	push_text("-/");
	pump();
	key_irq(0);
	assert(key_read_cols(8) == 0x7f && key_read_cols(3) == 0xff);
	key_irq(0);
	assert(key_read_cols(8) == 0xff && key_read_cols(3) == 0xff);
	key_irq(0);
	assert(key_read_cols(3) == 0x7f && key_read_cols(8) == 0xff);
	key_irq(0);
	assert(key_read_cols(3) == 0xff && key_read_cols(8) == 0xff);

	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT);
	push_key(SDL_KEYDOWN, SDLK_1, SDL_SCANCODE_1);
	push_text("&A");
	push_key(SDL_KEYUP, SDLK_1, SDL_SCANCODE_1);
	pump();
	key_irq(0);
	assert(key_read_cols(0) == 0xf7 && key_read_cols(6) == 0xff);
	assert(key_read_cols(8) == 0xff);
	key_irq(0);
	key_irq(0);
	assert(key_read_cols(4) == 0xfe && key_read_cols(8) == 0xdf);
	key_irq(0);
	assert(key_read_cols(8) == 0xfe);
	lose_focus();

	push_text("ab");
	pump();
	key_irq(0);
	assert(key_read_cols(4) == 0xfe && key_read_cols(6) == 0xff);
	key_irq(0);
	assert(key_read_cols(4) == 0xff);
	key_irq(0);
	assert(key_read_cols(6) == 0xfb);
	key_irq(0);

	push_key(SDL_KEYDOWN, SDLK_RCTRL, SDL_SCANCODE_RCTRL);
	push_key(SDL_KEYDOWN, SDLK_1, SDL_SCANCODE_1);
	pump();
	assert(key_read_cols(6) == 0xbf && key_read_cols(8) == 0xfe);
	key_irq(0);
	push_key(SDL_KEYUP, SDLK_1, SDL_SCANCODE_1);
	pump();
	assert(key_read_cols(6) == 0xff && key_read_cols(8) == 0xff);
	lose_focus();

	push_key(SDL_KEYDOWN, SDLK_LCTRL, SDL_SCANCODE_LCTRL);
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT);
	push_key(SDL_KEYDOWN, SDLK_1, SDL_SCANCODE_1);
	push_text("&");
	pump();
	key_irq(0);
	assert(key_read_cols(0) == 0xf7 && key_read_cols(6) == 0xff);
	assert(key_read_cols(8) == 0xfe);
	lose_focus();

	/* boot menu (CPU in native mode): Shift-8 is PET left shift + 8,
	   for the German ("(") and the US ("*") layout, and on the terminal */
	menu = 1;
	key_set_menu_digits(in_menu);
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT);
	push_key(SDL_KEYDOWN, SDLK_8, SDL_SCANCODE_8);
	push_text("(");
	pump();
	key_irq(0);
	assert(key_read_cols(3) == 0xbf && key_read_cols(8) == 0xfe);
	assert(key_read_cols(0) == 0xff);
	key_irq(0);
	lose_focus();
	push_key(SDL_KEYDOWN, SDLK_RSHIFT, SDL_SCANCODE_RSHIFT);
	push_key(SDL_KEYDOWN, SDLK_8, SDL_SCANCODE_8);
	push_text("*");
	pump();
	key_irq(0);
	assert(key_read_cols(3) == 0xbf && key_read_cols(8) == 0xfe);
	assert(key_read_cols(5) == 0xff);
	key_irq(0);
	lose_focus();
	terminal_char = '(';
	key_irq(0);
	assert(key_read_cols(3) == 0xbf && key_read_cols(8) == 0xfe);
	key_irq(0);
	/* outside the boot menu, "(" is the PET "(" key */
	menu = 0;
	push_key(SDL_KEYDOWN, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT);
	push_key(SDL_KEYDOWN, SDLK_8, SDL_SCANCODE_8);
	push_text("(");
	pump();
	key_irq(0);
	assert(key_read_cols(0) == 0xef && key_read_cols(3) == 0xff);
	key_irq(0);
	lose_focus();
	terminal_char = '(';
	key_irq(0);
	assert(key_read_cols(0) == 0xef && key_read_cols(3) == 0xff);
	key_irq(0);
	key_set_menu_digits(NULL);

	push_key(SDL_KEYDOWN, SDLK_LCTRL, SDL_SCANCODE_LCTRL);
	push_key(SDL_KEYDOWN, SDLK_RALT, SDL_SCANCODE_RALT);
	push_text("@");
	pump();
	key_irq(0);
	assert(key_read_cols(8) == 0xfd);
	lose_focus();

	push_text("\xc3\xa9" "a");
	pump();
	key_irq(0);
	assert(key_read_cols(4) == 0xfe);
	key_irq(0);
	push_key(SDL_KEYDOWN, SDLK_b, SDL_SCANCODE_B);
	pump();
	assert(key_read_cols(6) == 0xfb);
	key_irq(0);
	push_key(SDL_KEYUP, SDLK_b, SDL_SCANCODE_B);
	pump();
	assert(key_read_cols(6) == 0xff);
	push_key(SDL_KEYDOWN, SDLK_KP_1, SDL_SCANCODE_KP_1);
	pump();
	assert(key_read_cols(6) == 0xbf);
	key_irq(0);
	push_key(SDL_KEYUP, SDLK_KP_1, SDL_SCANCODE_KP_1);
	pump();
	assert(key_read_cols(6) == 0xff);
	push_key(SDL_KEYDOWN, SDLK_UP, SDL_SCANCODE_UP);
	push_key(SDL_KEYUP, SDLK_UP, SDL_SCANCODE_UP);
	pump();
	assert(key_read_cols(1) == 0xbf && key_read_cols(8) == 0xfe);
	key_irq(0);
	key_irq(0);
	assert(key_read_cols(1) == 0xff && key_read_cols(8) == 0xff);
	graphlib_cleanup();
	puts("SDL text input tests passed");
	return 0;
}
