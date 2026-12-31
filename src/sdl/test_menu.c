/* Emulator menu in the display window: hotkey, input grab and overlay */
#include <assert.h>
#include <curses.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL2/SDL.h>

#include "config.h"
#include "graphlib.h"
#include "menu.h"
#include "sdlmenu.h"

static const menu_display_t *display;
static int requests, keys, texts, releases;

/* instead of menu.c */
void menu_set_display(const menu_display_t *disp) { display = disp; }
void menu_request(void) { requests++; }

/* instead of config.c */
static config_t *options;
static const config_saved_t *saved;
static cfgmode_t *commands;
void config_register(config_t *pars) { options = pars; }
void config_register_saved(const config_saved_t *s) { saved = s; }
void config_register_cmds(cfgmode_t *cmds) { commands = cmds; }

static void check_size(int fullscreen, int width, int height) {
	SDL_Window *win = SDL_GetWindowFromID(1);
	int w, h;

	assert(win && graphlib_is_fullscreen() == fullscreen);
	assert(!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == !fullscreen);
	SDL_GetWindowSize(win, &w, &h);
	assert(w == width && h == height);
}

/*
 * The dummy display has 1024 x 768 pixels, so the double size does not fit. The window gets
 * the largest size that leaves space for its borders and the status bar
 */
static void test_fullscreen(void) {
	static menu_status_t status;
	const int w = GRAPHLIB_WIDTH, h = GRAPHLIB_HEIGHT;
	SDL_Window *win;
	char value[40] = "";
	int ww, wh, x, y;
	FILE *fp;

	/* default */
	assert(graphlib_init() == 0);
	sdlmenu_init();
	win = SDL_GetWindowFromID(1);
	SDL_GetWindowSize(win, &ww, &wh);
	SDL_GetWindowPosition(win, &x, &y);
	check_size(0, ww, wh);
	assert(ww > w && ww < 1024 && abs(ww * h - wh * w) <= w + h);
	display->status(&status);
	graphlib_update();
	SDL_GetWindowSize(win, &ww, &wh);
	assert(x > 0 && y >= 30 && x + ww < 1024 && y + wh <= 768 && y + wh > 740);
	display->status(NULL);

	/* full screen with the menu, and back */
	assert(!strcmp(commands[0].value(0), "off"));
	SDL_SetWindowSize(win, w * 5 / 4, h * 5 / 4);
	commands[0].cmd(0);
	check_size(1, 1024, 768);
	assert(!strcmp(commands[0].value(0), "on"));
	/* the picture changes its height while it is full screen */
	display->status(&status);
	graphlib_set_height(GRAPHLIB_HEIGHT_60HZ);
	graphlib_update();
	check_size(1, 1024, 768);
	commands[0].cmd(0);
	check_size(0, w * 5 / 4, (GRAPHLIB_HEIGHT_60HZ + GRAPHLIB_BAR_HEIGHT) * 5 / 4);
	display->status(NULL);
	graphlib_set_height(h);

	/* saved options */
	fp = tmpfile();
	assert(fp);
	saved->save(fp, saved->name);
	rewind(fp);
	assert(fgets(value, sizeof(value), fp) && !strcmp(value, "fullscreen=off\n"));
	fclose(fp);
	assert(saved->load("on") == 0);
	check_size(1, 1024, 768);
	assert(saved->load("nothing") != 0);
	saved->reset();
	assert(!graphlib_is_fullscreen());
	graphlib_cleanup();

	/* option, before there is a window */
	assert(!strcmp(options[0].lname, "fullscreen") && options[0].sname == 'f');
	assert(options[0].set_param(NULL) == 0);
	assert(graphlib_init() == 0);
	check_size(1, 1024, 768);
	graphlib_set_fullscreen(0);
	graphlib_cleanup();
}

static void emu_key(int keycode, int scancode, int pressed) {
	if (scancode == -1) releases++;
	else if (scancode >= 0) keys++;
}
static void emu_text(const char *text) { texts++; }

static void push_key(int down, int sym, int mod, int repeat) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
	e.key.repeat = repeat;
	e.key.keysym.sym = sym;
	e.key.keysym.scancode = SDL_GetScancodeFromKey(sym);
	e.key.keysym.mod = mod;
	assert(SDL_PushEvent(&e) == 1);
}

static void push_text(const char *text) {
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = SDL_TEXTINPUT;
	strcpy(e.text.text, text);
	assert(SDL_PushEvent(&e) == 1);
}

int main(void) {
	static graphlib_pixel_t before[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
	static menu_screen_t scr;
	graphlib_pixel_t *fb;

	sdlmenu_config_init();
	test_fullscreen();
	assert(graphlib_init() == 0);
	graphlib_poll_events();
	graphlib_set_key_callback(emu_key);
	graphlib_set_text_callback(emu_text);
	sdlmenu_init();
	assert(display);
	display->set_esc('p');

	/* only Ctrl-P opens the menu, and the machine does not see it */
	push_key(1, SDLK_p, 0, 0);
	push_key(1, SDLK_p, KMOD_LCTRL | KMOD_RALT, 0);
	push_key(1, SDLK_o, KMOD_LCTRL, 0);
	assert(graphlib_poll_events() == 0);
	assert(requests == 0 && keys == 3);
	push_key(1, SDLK_p, KMOD_RCTRL, 0);
	push_key(1, SDLK_p, KMOD_RCTRL, 1);
	assert(graphlib_poll_events() == 0);
	assert(requests == 1 && keys == 3);

	/* the framebuffer of the machine is left alone */
	fb = graphlib_get_framebuffer();
	memset(fb, 0x5a, sizeof(before));
	memcpy(before, fb, sizeof(before));
	releases = 0;
	display->open();
	assert(releases == 1);
	scr.rows = MENU_ROWS;
	scr.cols = MENU_COLS;
	memset(scr.ch, 'A', sizeof(scr.ch));
	display->show(&scr);
	/* largest size, as used by the monitor */
	scr.rows = MENU_CON_ROWS;
	scr.cols = MENU_CON_COLS;
	display->show(&scr);
	assert(!memcmp(before, fb, sizeof(before)));

	/* keys only go to the menu, repeats of the hotkey do not close it */
	assert(display->getkey() == ERR);
	push_key(1, SDLK_p, KMOD_LCTRL, 1);
	assert(display->getkey() == ERR);
	push_key(1, SDLK_t, 0, 0);
	push_text("t");
	push_key(0, SDLK_t, 0, 0);
	push_key(1, SDLK_DOWN, 0, 0);
	push_key(1, SDLK_RETURN, 0, 0);
	push_key(1, SDLK_ESCAPE, 0, 0);
	push_key(1, SDLK_p, KMOD_LCTRL, 0);
	assert(display->getkey() == 't');
	assert(display->getkey() == KEY_DOWN);
	assert(display->getkey() == '\r');
	assert(display->getkey() == 27);
	assert(display->getkey() == ('p' & 0x1f));
	assert(display->getkey() == ERR);
	assert(requests == 1 && keys == 3 && texts == 0);

	/* show the machine: Shift alone does not count as a key, any other does */
	display->view(1);
	push_key(1, SDLK_LSHIFT, KMOD_LSHIFT, 0);
	assert(display->getkey() == ERR);
	push_key(1, SDLK_r, 0, 0);
	push_text("r");
	assert(display->getkey() != ERR);
	assert(display->getkey() == ERR);
	/* and it does not select a menu entry, even if it is held for longer */
	display->view(0);
	push_text("r");
	push_key(1, SDLK_r, 0, 1);
	push_text("r");
	push_key(1, SDLK_DOWN, 0, 1);
	assert(display->getkey() == ERR);
	push_key(0, SDLK_r, 0, 0);
	push_key(1, SDLK_r, 0, 0);
	push_text("r");
	assert(display->getkey() == 'r');
	/* F5, and the hotkey */
	display->view(1);
	push_key(1, SDLK_F5, 0, 0);
	assert(display->getkey() != ERR);
	push_key(1, SDLK_p, KMOD_LCTRL, 0);
	assert(display->getkey() != ERR);
	display->view(0);
	assert(requests == 1 && keys == 3 && texts == 0);

	/* and to the machine again when it is closed */
	display->close();
	push_key(1, SDLK_t, 0, 0);
	push_text("t");
	assert(graphlib_poll_events() == 0);
	assert(keys == 4 && texts == 1);

	/* status line: makes the window higher, and leaves the framebuffer alone */
	{
		static menu_status_t status;
		SDL_Window *win = SDL_GetWindowFromID(1);
		int w, h;

		assert(win);
		SDL_SetWindowSize(win, GRAPHLIB_WIDTH, GRAPHLIB_HEIGHT);
		SDL_GetWindowSize(win, &w, &h);
		assert(w == GRAPHLIB_WIDTH && h == GRAPHLIB_HEIGHT);
		memset(status.text, 'A', MENU_COLS);
		for (status.num_leds = 0; status.num_leds < MENU_MAX_LEDS; status.num_leds++) {
			status.led[status.num_leds].unit = 8 + status.num_leds;
			status.led[status.num_leds].state = MENU_LED_ON;
		}
		display->status(&status);
		graphlib_update();
		SDL_GetWindowSize(win, &w, &h);
		assert(w == GRAPHLIB_WIDTH && h == GRAPHLIB_HEIGHT + GRAPHLIB_BAR_HEIGHT);
		/* in a scaled window, the picture keeps its scale */
		SDL_SetWindowSize(win, 2 * w, 2 * h);
		display->status(NULL);
		graphlib_update();
		SDL_GetWindowSize(win, &w, &h);
		assert(w == 2 * GRAPHLIB_WIDTH && h == 2 * GRAPHLIB_HEIGHT);
		assert(!memcmp(before, fb, sizeof(before)));
		/* less rows, with and without the status line */
		graphlib_set_height(GRAPHLIB_HEIGHT_60HZ);
		graphlib_update();
		SDL_GetWindowSize(win, &w, &h);
		assert(w == 2 * GRAPHLIB_WIDTH && h == 2 * GRAPHLIB_HEIGHT_60HZ);
		display->status(&status);
		SDL_GetWindowSize(win, &w, &h);
		assert(h == 2 * (GRAPHLIB_HEIGHT_60HZ + GRAPHLIB_BAR_HEIGHT));
		graphlib_set_height(GRAPHLIB_HEIGHT);
		SDL_GetWindowSize(win, &w, &h);
		assert(h == 2 * (GRAPHLIB_HEIGHT + GRAPHLIB_BAR_HEIGHT));
		display->status(NULL);
	}

	graphlib_cleanup();
	puts("menu tests passed");
	return 0;
}
