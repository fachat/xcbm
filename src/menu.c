
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ccurses.h"
#include "menu.h"
#include "stop.h"

#define	POLL_MS		20

static const menu_display_t *display = NULL;
static char esc_char = 'p';
static int requested = 0;

static WINDOW *win = NULL;
static int saved_escdelay;
static menu_screen_t shown;

/* ------------------------------------------------------------------- */

void menu_clear(menu_screen_t *scr, int rows, int cols) {
	scr->rows = rows;
	scr->cols = cols;
	memset(scr->ch, ' ', sizeof(scr->ch));
	memset(scr->attr, MENU_NORMAL, sizeof(scr->attr));
}

void menu_text(menu_screen_t *scr, int row, int col, int attr, const char *text) {
	if (row < 0 || row >= scr->rows) {
		return;
	}
	for (; *text && col < scr->cols; text++, col++) {
		scr->ch[row][col] = isprint((unsigned char)*text) ? *text : '?';
		scr->attr[row][col] = attr;
	}
}

void menu_row_attr(menu_screen_t *scr, int row, int attr) {
	if (row >= 0 && row < scr->rows) {
		memset(scr->attr[row], attr, scr->cols);
	}
}

/* ------------------------------------------------------------------- */

void menu_set_display(const menu_display_t *disp) {
	display = disp;
	if (display) {
		display->set_esc(esc_char);
	}
}

int menu_has_display(void) {
	return display != NULL;
}

void menu_set_status(const menu_status_t *status) {
	if (display) {
		display->status(status);
	}
}

void menu_set_esc_char(char c) {
	esc_char = tolower((unsigned char)c);
	if (display) {
		display->set_esc(esc_char);
	}
}

void menu_request(void) {
	requested = 1;
}

int menu_requested(void) {
	int rv = requested;
	requested = 0;
	return rv;
}

/* ------------------------------------------------------------------- */

/*
 * The menu has its own curses window. So stdscr still has the screen of the
 * emulated machine, and only needs to be redrawn when the menu is closed.
 */
void menu_open(void) {
	win = newwin(0, 0, 0, 0);
	if (win) {
		keypad(win, TRUE);
		meta(win, TRUE);
		nodelay(win, TRUE);
		leaveok(win, TRUE);
	}
	/* do not wait a second to see whether ESC is a function key */
	saved_escdelay = ESCDELAY;
	set_escdelay(100);

	if (display) {
		display->open();
	}
}

static void draw_terminal(void) {
	int r, c;
	int rows, cols;

	if (!win) {
		return;
	}
	getmaxyx(win, rows, cols);
	werase(win);
	for (r = 0; r < shown.rows && r < rows; r++) {
		for (c = 0; c < shown.cols && c < cols; c++) {
			chtype ch = (unsigned char)shown.ch[r][c];
			if (shown.attr[r][c] & MENU_REVERSE) ch |= A_REVERSE;
			if (shown.attr[r][c] & MENU_BOLD) ch |= A_BOLD;
			mvwaddch(win, r, c, ch);
		}
	}
	wrefresh(win);
}

void menu_show(const menu_screen_t *scr) {
	shown = *scr;
	draw_terminal();
	if (display) {
		display->show(scr);
	}
}

int menu_getkey(void) {
	int c;

	for (;;) {
		c = win ? wgetch(win) : ERR;
		if (c == KEY_RESIZE) {
			wresize(win, LINES, COLS);
			clearok(win, TRUE);
			draw_terminal();
			continue;
		}
		if (c == ERR && display) {
			c = display->getkey();
		}
		if (c != ERR) {
			return c;
		}
		// wait a bit to release CPU
		napms(POLL_MS);
	}
}

void menu_view(void) {
	int c;

	if (win) {
		touchwin(stdscr);
		refresh();
	}
	if (display) {
		display->view(1);
	}
	for (;;) {
		c = win ? wgetch(stdscr) : ERR;
		if (c == KEY_RESIZE) {
			clearok(stdscr, TRUE);
			refresh();
			continue;
		}
		if (c == ERR && display) {
			c = display->getkey();
		}
		if (c != ERR) {
			break;
		}
		napms(POLL_MS);
	}
	/* the rest of an unknown function key must not select a menu entry */
	flushinp();
	if (win) {
		wresize(win, LINES, COLS);
		touchwin(win);
	}
	if (display) {
		display->view(0);
	}
}

void menu_close(void) {
	set_escdelay(saved_escdelay);
	if (win) {
		delwin(win);
		win = NULL;
		touchwin(stdscr);
		refresh();
	}
	if (display) {
		display->close();
	}
	/* a second request while the menu was open */
	requested = 0;
}

/* ------------------------------------------------------------------- */

/*
 * Console for the monitor
 *
 * The terminal does its own line editing, echo and scrolling. For the display
 * window, this is done here.
 */

#define	CON_TEXT_ROWS	(MENU_CON_ROWS - 1)	/* first row is the title */
#define	CON_LINES	2000			/* scroll back buffer */
#define	CON_HISTORY	50

/* ring buffer; the last line is the one that is currently written (the prompt) */
static char con_text[CON_LINES][MENU_CON_COLS + 1];
static int con_last = 0;		/* index of the last line */
static int con_used = 1;		/* number of lines in the buffer */
static int con_col = 0;			/* write position in the last line */
static int con_scroll = 0;		/* number of lines scrolled back */
static int con_shown = 0;		/* the window currently shows the console */

/* the line that is being entered in the window */
static char con_input[MENU_CON_COLS];
static int con_len = 0;
static int con_cursor = 0;

static char con_history[CON_HISTORY][MENU_CON_COLS];
static int con_hist_num = 0;
static int con_hist_pos = 0;		/* == con_hist_num for the new line */

static void con_newline(void) {
	con_last = (con_last + 1) % CON_LINES;
	if (con_used < CON_LINES) {
		con_used++;
	}
	con_text[con_last][0] = 0;
	con_col = 0;
}

static void con_write(const char *text) {
	for (; *text; text++) {
		char *line = con_text[con_last];
		if (*text == '\n') {
			con_newline();
		} else if (*text == '\r') {
			con_col = 0;
		} else {
			if (con_col >= MENU_CON_COLS) {
				con_newline();
				line = con_text[con_last];
			}
			if (!line[con_col]) {
				line[con_col + 1] = 0;
			}
			line[con_col++] = isprint((unsigned char)*text) ? *text : ' ';
		}
	}
}

int menu_con_printf(const char *format, ...) {
	char buf[1024];
	va_list args;
	int n;

	va_start(args, format);
	n = vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);

	fputs(buf, stdout);
	con_write(buf);
	return n;
}

static void con_draw(void) {
	menu_screen_t scr;
	char buf[MENU_CON_COLS + 1];
	int visible = con_used < CON_TEXT_ROWS ? con_used : CON_TEXT_ROWS;
	int first = con_used - visible - con_scroll;	/* 0 is the oldest line */
	int r, col;

	menu_clear(&scr, MENU_CON_ROWS, MENU_CON_COLS);

	snprintf(buf, sizeof(buf), "Machine language monitor        help: commands  "
		"PgUp/PgDn: scroll  c, Ctrl-%c: continue", toupper((unsigned char)esc_char));
	menu_text(&scr, 0, 1, MENU_NORMAL, buf);
	menu_row_attr(&scr, 0, MENU_REVERSE);

	for (r = 0; r < visible; r++) {
		int line = (con_last - con_used + 1 + first + r + CON_LINES) % CON_LINES;
		menu_text(&scr, r + 1, 0, MENU_NORMAL, con_text[line]);
	}
	if (!con_scroll) {
		/* input line behind the prompt */
		menu_text(&scr, visible, con_col, MENU_BOLD, con_input);
		col = con_col + con_cursor;
		if (col < MENU_CON_COLS) {
			scr.attr[visible][col] = MENU_REVERSE;
		}
	}
	display->show(&scr);
}

static void con_set_input(const char *text) {
	snprintf(con_input, sizeof(con_input), "%s", text);
	con_len = con_cursor = strlen(con_input);
}

static void con_add_history(void) {
	if (con_len && !(con_hist_num && !strcmp(con_history[con_hist_num - 1], con_input))) {
		if (con_hist_num == CON_HISTORY) {
			memmove(con_history[0], con_history[1], sizeof(con_history) - sizeof(con_history[0]));
			con_hist_num--;
		}
		strcpy(con_history[con_hist_num++], con_input);
	}
	con_hist_pos = con_hist_num;
}

static void con_delete(int pos) {
	if (pos >= 0 && pos < con_len) {
		memmove(con_input + pos, con_input + pos + 1, con_len - pos);
		con_len--;
	}
}

static void con_do_scroll(int lines) {
	int max = con_used > CON_TEXT_ROWS ? con_used - CON_TEXT_ROWS : 0;
	con_scroll += lines;
	if (con_scroll > max) con_scroll = max;
	if (con_scroll < 0) con_scroll = 0;
}

/* handle a key from the window. Returns true when the input line is complete */
static int con_key(int c) {
	int step;

	if (c == KEY_PPAGE || c == KEY_NPAGE) {
		step = CON_TEXT_ROWS - 1;
		con_do_scroll(c == KEY_PPAGE ? step : -step);
		return 0;
	}
	/* anything else is about the input line, so show it */
	con_scroll = 0;

	if (c == (esc_char & 0x1f)) {
		/* the key that opens the menu also leaves the monitor */
		con_set_input("c");
		return 1;
	}
	switch (c) {
	case '\r':
	case KEY_ENTER:
		con_add_history();
		return 1;
	case 27:
		con_set_input("");
		con_hist_pos = con_hist_num;
		break;
	case KEY_BACKSPACE:
		if (con_cursor > 0) {
			con_delete(--con_cursor);
		}
		break;
	case KEY_DC:
		con_delete(con_cursor);
		break;
	case KEY_LEFT:
		if (con_cursor > 0) con_cursor--;
		break;
	case KEY_RIGHT:
		if (con_cursor < con_len) con_cursor++;
		break;
	case KEY_HOME:
		con_cursor = 0;
		break;
	case KEY_END:
		con_cursor = con_len;
		break;
	case KEY_UP:
		if (con_hist_pos > 0) {
			con_set_input(con_history[--con_hist_pos]);
		}
		break;
	case KEY_DOWN:
		if (con_hist_pos < con_hist_num) {
			con_hist_pos++;
			con_set_input(con_hist_pos < con_hist_num ? con_history[con_hist_pos] : "");
		}
		break;
	default:
		/* keep it on one row, together with the prompt and the cursor */
		if (c >= 32 && c < 127 && con_col + con_len < MENU_CON_COLS - 1) {
			memmove(con_input + con_cursor + 1, con_input + con_cursor,
				con_len - con_cursor + 1);
			con_input[con_cursor++] = c;
			con_len++;
		}
	}
	return 0;
}

/* return the line from the window in the same way as getline() */
static ssize_t con_take_input(char **line, size_t *llen) {
	size_t len = con_len + 1;

	if (*llen < len + 1) {
		char *p = realloc(*line, len + 1);
		if (!p) {
			return -1;
		}
		*line = p;
		*llen = len + 1;
	}
	sprintf(*line, "%s\n", con_input);
	con_set_input("");

	/* show it in the terminal as well */
	fputs(*line, stdout);
	con_write(*line);
	return len;
}

ssize_t menu_con_getline(char **line, size_t *llen) {
	struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
	ssize_t len;
	int n, c;

	fflush(stdout);

	if (!display) {
		/* only the terminal, so just wait there */
		return cur_getline(line, llen);
	}
	if (!con_shown) {
		con_shown = 1;
		display->open();
		/* otherwise poll() would not see lines that are already buffered */
		setvbuf(stdin, NULL, _IONBF, 0);
	}
	con_scroll = 0;
	con_draw();

	for (;;) {
		if (stop_get_flag()) {
			errno = EINTR;
			return -1;
		}
		n = poll(&pfd, 1, POLL_MS);
		if (n > 0) {
			len = cur_getline(line, llen);
			if (len > 0) {
				con_scroll = 0;
				con_write(*line);
			}
			return len;
		}
		if (n < 0 && errno != EINTR) {
			return -1;
		}
		n = 0;
		while ((c = display->getkey()) != ERR) {
			n = 1;
			if (con_key(c)) {
				return con_take_input(line, llen);
			}
		}
		if (n) {
			con_draw();
		}
	}
}

void menu_con_done(void) {
	if (con_shown) {
		con_shown = 0;
		con_set_input("");
		display->close();
		requested = 0;
	}
}

