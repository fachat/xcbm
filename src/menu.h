
/*
 * Full screen emulator menu, shown on the terminal and - if there is one - in
 * the display window at the same time. The emulation is paused meanwhile, and
 * the menu takes input from both.
 *
 * What is in the menu is defined in config.c
 *
 * The machine language monitor (mon/mon.c) also runs in both.
 */

#include <sys/types.h>

/* size of the menu, fits on a standard terminal */
#define	MENU_COLS	80
#define	MENU_ROWS	24

/* size of the monitor in the display window, which is also the largest size */
#define	MENU_CON_COLS	90
#define	MENU_CON_ROWS	36

/* character attributes */
#define	MENU_NORMAL	0
#define	MENU_REVERSE	1
#define	MENU_BOLD	2

typedef struct {
	int		rows, cols;
	char		ch[MENU_CON_ROWS][MENU_CON_COLS];
	unsigned char	attr[MENU_CON_ROWS][MENU_CON_COLS];
} menu_screen_t;

void menu_clear(menu_screen_t *scr, int rows, int cols);

/* write a text; what does not fit into the row is cut off */
void menu_text(menu_screen_t *scr, int row, int col, int attr, const char *text);

/* set the attributes of a complete row */
void menu_row_attr(menu_screen_t *scr, int row, int attr);

/* status line below the picture in the display window */
#define	MENU_MAX_LEDS	8
#define	MENU_LED_OFF	0
#define	MENU_LED_ON	1
typedef struct {
	char		text[MENU_COLS + 1];
	int		num_leds;
	struct {
		int	unit;		// number to show
		int	state;
	}		led[MENU_MAX_LEDS];
} menu_status_t;

/* functions of a display window, see sdl/sdlmenu.c */
typedef struct {
	void	(*open)(void);		// take over the window and its input
	void	(*show)(const menu_screen_t *scr);
	int	(*getkey)(void);	// key (as from curses), or ERR if there is none
	void	(*close)(void);		// give it back to the emulated machine
	void	(*view)(int on);	// show the emulated machine instead, but keep the input
	void	(*status)(const menu_status_t *status);	// NULL for no status line
	void	(*set_esc)(char c);	// call menu_request() on Ctrl-<c> in the window
} menu_display_t;

void menu_set_display(const menu_display_t *display);

/* true if there is a display window */
int menu_has_display(void);

/* update the status line in the display window, or remove it with NULL */
void menu_set_status(const menu_status_t *status);

/* character that opens the menu together with Ctrl */
void menu_set_esc_char(char c);

/* the display window asks for the menu. As this comes from within the emulation
   of the video chip, it is opened with the next keyboard poll (esc_getch()) */
void menu_request(void);

/* returns true (once) after menu_request() */
int menu_requested(void);

void menu_open(void);
void menu_show(const menu_screen_t *scr);
int menu_getkey(void);			// waits for a key from terminal or window
void menu_view(void);			// show the emulated machine until a key is pressed
void menu_close(void);

/* ------------------------------------------------------------------- */
/*
 * Line based console for the monitor. It uses the terminal in line mode (i.e.
 * after cur_exit()), and the display window. The output goes to both, and a line
 * can be entered in either of them.
 */

int menu_con_printf(const char *format, ...);

/*
 * Get a line, like getline(). Returns -1 (and errno) on error, or when
 * interrupted by Ctrl-C.
 */
ssize_t menu_con_getline(char **line, size_t *llen);

/* give the display window back to the emulated machine */
void menu_con_done(void);

