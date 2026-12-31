/*
 * Emulator menu and monitor in the display window
 *
 * This uses its own font and its own pixel buffer (graphlib overlay), so it
 * neither depends on nor changes anything of the emulated video.
 */

#include <curses.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "graphlib.h"
#include "menu.h"
#include "menufont.h"
#include "sdlmenu.h"

#define	MAX_ROW_HEIGHT	20		/* some space between the lines */

#define	COL_BACK	GRAPHLIB_RGB(0x00, 0x00, 0x40)
#define	COL_TEXT	GRAPHLIB_RGB(0xc0, 0xc0, 0xc0)
#define	COL_BOLD	GRAPHLIB_RGB(0xff, 0xff, 0xff)

/* SDL keycodes for non-printing keys encode their SDL scancode. */
#define SDL_SPECIAL(scan) (0x40000000 | (scan))

static graphlib_pixel_t pixels[GRAPHLIB_HEIGHT * GRAPHLIB_WIDTH];

#define	QUEUE_SIZE	128
static int queue[QUEUE_SIZE];
static int queue_len;

static void put_key(int key) {
	if (queue_len < QUEUE_SIZE) {
		queue[queue_len++] = key;
	}
}

/* while the emulated machine is shown, any key goes back to the menu */
static int viewing;
/* that key is still pressed: ignore its text and repeats */
static int ignore_key;

/* printable characters come as text, as only this knows the keyboard layout */
static void text_event(const char *text) {
	if (viewing || ignore_key) {
		return;
	}
	for (; *text; text++) {
		if (*text >= 32 && *text < 127) {
			put_key(*text);
		}
	}
}

static void key_event(int keycode, int scancode, int pressed) {
	if (!pressed) {
		return;
	}
	if (viewing) {
		/* not for Shift, Ctrl, Alt and GUI alone */
		if (pressed == 1 && !(scancode >= 224 && scancode <= 231)) {
			put_key(' ');
		}
		return;
	}
	if (pressed == 1) {
		ignore_key = 0;
	} else if (ignore_key) {
		return;
	}
	switch (keycode) {
	case SDL_SPECIAL(82): put_key(KEY_UP); return;
	case SDL_SPECIAL(81): put_key(KEY_DOWN); return;
	case SDL_SPECIAL(80): put_key(KEY_LEFT); return;
	case SDL_SPECIAL(79): put_key(KEY_RIGHT); return;
	case SDL_SPECIAL(75): put_key(KEY_PPAGE); return;
	case SDL_SPECIAL(78): put_key(KEY_NPAGE); return;
	case 8: put_key(KEY_BACKSPACE); return;
	case 127: put_key(KEY_DC); return;
	}
	if (pressed == 2) {
		return;
	}
	switch (keycode) {
	case 13: case SDL_SPECIAL(88): put_key('\r'); break;
	case 27: put_key(27); break;
	case SDL_SPECIAL(74): put_key(KEY_HOME); break;
	case SDL_SPECIAL(77): put_key(KEY_END); break;
	}
}

/* the hotkey opens the menu, and closes it again */
static int menu_active;
static char esc;

static void hotkey_event(void) {
	if (menu_active) {
		put_key(esc & 0x1f);
	} else {
		menu_request();
	}
}

static void sdl_set_esc(char c) {
	esc = c;
	graphlib_set_hotkey(c, hotkey_event);
}

static void sdl_open(void) {
	queue_len = 0;
	viewing = ignore_key = 0;
	menu_active = 1;
	memset(pixels, COL_BACK, sizeof(pixels));
	graphlib_grab_input(key_event, text_event);
	graphlib_set_overlay(pixels);
}

/* draw a character, centered in the given height */
static void draw_char(graphlib_pixel_t *p, int ch, graphlib_pixel_t fg, graphlib_pixel_t bg, int height) {
	int x, y;
	int glyph_y = (height - MENUFONT_HEIGHT) / 2;

	if (ch < MENUFONT_FIRST || ch > MENUFONT_LAST) {
		ch = '?';
	}
	for (y = 0; y < height; y++, p += GRAPHLIB_WIDTH) {
		int g = y - glyph_y;
		int bits = (g >= 0 && g < MENUFONT_HEIGHT)
			? menufont[ch - MENUFONT_FIRST][g] : 0;
		for (x = 0; x < MENUFONT_WIDTH; x++) {
			p[x] = bits & (0x80 >> x) ? fg : bg;
		}
	}
}

static void sdl_show(const menu_screen_t *scr) {
	int r, c;
	int height = graphlib_get_height() / scr->rows;
	int left = (GRAPHLIB_WIDTH - scr->cols * MENUFONT_WIDTH) / 2;
	int top;

	if (height > MAX_ROW_HEIGHT) {
		height = MAX_ROW_HEIGHT;
	}
	top = (graphlib_get_height() - scr->rows * height) / 2;

	for (r = 0; r < scr->rows; r++) {
		for (c = 0; c < scr->cols; c++) {
			int ch = (unsigned char)scr->ch[r][c];
			int attr = scr->attr[r][c];
			graphlib_pixel_t fg = attr & MENU_BOLD ? COL_BOLD : COL_TEXT;
			graphlib_pixel_t bg = COL_BACK;
			graphlib_pixel_t *p = pixels
				+ (top + r * height) * GRAPHLIB_WIDTH
				+ left + c * MENUFONT_WIDTH;

			if (attr & MENU_REVERSE) {
				bg = fg;
				fg = COL_BACK;
			}
			draw_char(p, ch, fg, bg, height);
		}
	}
	graphlib_update();
}

static int sdl_getkey(void) {
	int key;

	if (!queue_len && graphlib_poll_events()) {
		/* window closed, same as while the emulation runs */
		exit(EXIT_SUCCESS);
	}
	if (!queue_len) {
		return ERR;
	}
	key = queue[0];
	memmove(queue, queue + 1, --queue_len * sizeof(queue[0]));
	return key;
}

static void sdl_view(int on) {
	viewing = on;
	ignore_key = !on;
	queue_len = 0;
	graphlib_set_overlay(on ? NULL : pixels);
	graphlib_update();
}

/* status line below the picture: text on the left, drive LEDs on the right */

#define	BAR_HEIGHT	GRAPHLIB_BAR_HEIGHT
#define	BAR_MARGIN	8
#define	LED_WIDTH	16
#define	LED_HEIGHT	8
#define	LED_SPACE	12		/* between the drives */

#define	COL_BAR		GRAPHLIB_RGB(0x20, 0x20, 0x40)
#define	COL_LED_ON	GRAPHLIB_RGB(0xff, 0x20, 0x00)
#define	COL_LED_OFF	GRAPHLIB_RGB(0x40, 0x00, 0x00)

static graphlib_pixel_t bar[BAR_HEIGHT * GRAPHLIB_WIDTH];

static void bar_text(int x, const char *text, graphlib_pixel_t col) {
	for (; *text && x + MENUFONT_WIDTH <= GRAPHLIB_WIDTH; text++, x += MENUFONT_WIDTH) {
		draw_char(bar + x, (unsigned char)*text, col, COL_BAR, BAR_HEIGHT);
	}
}

static void sdl_status(const menu_status_t *status) {
	char buf[16];
	int i, y, width;
	int x = GRAPHLIB_WIDTH - BAR_MARGIN;

	if (!status) {
		graphlib_set_status_bar(NULL, 0);
		return;
	}
	memset(bar, COL_BAR, sizeof(bar));
	bar_text(BAR_MARGIN, status->text, COL_TEXT);

	for (i = status->num_leds - 1; i >= 0; i--) {
		x -= LED_WIDTH;
		for (y = 0; y < LED_HEIGHT; y++) {
			memset(bar + ((BAR_HEIGHT - LED_HEIGHT) / 2 + y) * GRAPHLIB_WIDTH + x,
				status->led[i].state == MENU_LED_ON ? COL_LED_ON : COL_LED_OFF,
				LED_WIDTH);
		}
		snprintf(buf, sizeof(buf), "%d", status->led[i].unit);
		width = (strlen(buf) + 1) * MENUFONT_WIDTH;
		x -= width;
		bar_text(x, buf, COL_TEXT);
		x -= LED_SPACE;
	}
	if (status->num_leds) {
		bar_text(x + LED_SPACE - 6 * MENUFONT_WIDTH, "Drive", COL_TEXT);
	}
	graphlib_set_status_bar(bar, BAR_HEIGHT);
}

static void sdl_close(void) {
	graphlib_set_overlay(NULL);
	graphlib_grab_input(NULL, NULL);
	menu_active = 0;
}

static const menu_display_t sdl_display = {
	sdl_open,
	sdl_show,
	sdl_getkey,
	sdl_close,
	sdl_view,
	sdl_status,
	sdl_set_esc
};

/* full screen */

static int option_fullscreen(const char *par) {
	(void)par;
	graphlib_set_fullscreen(1);
	return 0;
}

static config_t screen_pars[] = {
	{ "fullscreen", 'f', NULL, option_fullscreen, "Start in full screen, without window borders" },
	{ NULL }
};

static const char *screen_value(int arg) {
	(void)arg;
	return graphlib_is_fullscreen() ? "on" : "off";
}

static void screen_save(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, screen_value(0));
}

static int screen_load(const char *value) {
	if (strcmp(value, "on") && strcmp(value, "off")) return -1;
	graphlib_set_fullscreen(!strcmp(value, "on"));
	return 0;
}

static void screen_reset(void) {
	graphlib_set_fullscreen(0);
}

static const config_saved_t screen_saved = { "fullscreen", screen_save, screen_load, screen_reset };

static int screen_toggle(int arg) {
	(void)arg;
	graphlib_set_fullscreen(!graphlib_is_fullscreen());
	return CFG_STAY;
}

static cfgmode_t screen_cmds[] = {
	{ "f", screen_toggle, "Full screen", screen_value },
	{ NULL }
};

void sdlmenu_config_init(void) {
	config_register(screen_pars);
	config_register_saved(&screen_saved);
}

void sdlmenu_init(void) {
	if (graphlib_get_framebuffer()) {
		menu_set_display(&sdl_display);
		config_register_cmds(screen_cmds);
	}
}
