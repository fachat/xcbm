
#include <curses.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "types.h"
#include "config.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "video.h"
#include "ccurses.h"
#include "mem.h"
#include "mon.h"
#include "menu.h"
#include "vdrive.h"


static char cf_esc_char = 'p';
static float cf_speed_ratio = 0.;
static float cf_target_speed = 0.;
static int cf_shiftmap = 0;
static int cf_trace_enabled = 0;
static int cf_status_line = 1;		/* in the display window */

#define	MAXLINE 80

static char line[MAXLINE];

static void restart_load(void);

/* ------------------------------------------------------------------- */

static config_t **config_list = NULL;
static int config_list_size = 0;

void config_register(config_t pars[]) {

	config_list = reallocarray(config_list, sizeof(config_t*), ++config_list_size);

	config_list[config_list_size - 1] = pars;
}

int config_parse(int argc, char *argv[]) {

	int argp = 1;
	int p, q, l;
	config_t *cp;
	char *par;
	config_t *found;
	char *par_found;

	while (argp < argc) {

		logout(0, "par: %s", argv[argp]);
		par = argv[argp];
		found = NULL;
		par_found = NULL;

		if (par[0] != '-') {
			return argp;
		}
	
		for (p = 0; p < config_list_size; p++) {
			cp = config_list[p];
			
			for (q = 0; cp[q].lname != NULL; q++) {
 
				if (par[1] == cp[q].sname) {
					found = &cp[q];
					if (found->param) {
						if (par[2] != 0) {
							par_found = par+2;
						} else {
							if (argp+1 < argc) {
								par_found = argv[++argp];
							}
						}
					}
				} else
				if (par[1] == '-') {
					l = strlen(cp[q].lname);
					if (strncmp(par+2, cp[q].lname, l) == 0) {
						if (cp[q].param) {
							if (par[2+l] == 0) {
								printf("Missing parameter '%s' for option '%s'\n",
									cp[q].param, cp[q].lname);
								return -1;
							}
							if (par[2+l] == '=') {
								found = &cp[q];
								par_found = par+3+l;
							}
						} else {
							if (par[2+l] == 0) {
								found = &cp[q];
							}
						}
					}
				}
				if (found) break;
			}
			if (found) break;
		}

		if (!found) {
			printf("unknown option '%s'!\n", argv[argp]);
			return -1;
		}

		if (found->param && !par_found) {
			printf("Missing parameter for option '%s'\n", found->lname);
			return -1;
		}

		if (found->set_param(par_found)) {
			printf("error evaluating option '%s'\n", found->lname);
			return -1;
		}

		argp++;
	}
	restart_load();
	return argp;
}


void config_print() {

	int p = 0;
	int q;
	config_t *cp;

	while (p < config_list_size) {
		cp = config_list[p];
		p++;

		for (q = 0; cp[q].lname != NULL; q++) {

			if (cp[q].param == NULL) {
				printf("--%s\n",
					cp[q].lname);
			} else {
				printf("--%s=<%s>\n",
					cp[q].lname, 
					cp[q].param);
			}
			if (cp[q].sname != 0) {
				if (cp[q].param == NULL) {
					printf("-%c\n",
						cp[q].sname);
				} else {
					printf("-%c <%s>\n",
						cp[q].sname,
						cp[q].param);
				}
			}
			printf("  %s\n", cp[q].desc); 
		} 
	}
}

/* ------------------------------------------------------------------- */

/* drives with an LED in the status line */
#define	FIRST_UNIT	8
#define	LAST_UNIT	15

#define	BLINK_MS	300

static int blink_phase(void) {
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec * 1000ll + now.tv_nsec / 1000000) / BLINK_MS % 2;
}

/* get the drive LEDs. For an error, the LED blinks */
static void get_leds(menu_status_t *status) {
	int unit, led;

	status->num_leds = 0;
	for (unit = FIRST_UNIT; unit <= LAST_UNIT && status->num_leds < MENU_MAX_LEDS; unit++) {
		led = vdrive_get_led(unit);
		if (led == VDRIVE_LED_NONE) {
			continue;
		}
		if (led == VDRIVE_LED_ERROR) {
			led = blink_phase() ? VDRIVE_LED_ON : VDRIVE_LED_OFF;
		}
		status->led[status->num_leds].unit = unit;
		status->led[status->num_leds].state = led == VDRIVE_LED_ON ? MENU_LED_ON : MENU_LED_OFF;
		status->num_leds++;
	}
}

/* status line in the display window */
static void update_window_status(menu_status_t *status) {

	if (!cf_status_line) {
		menu_set_status(NULL);
		return;
	}
	snprintf(status->text, sizeof(status->text), "Speed: %3.0f%% (limit %.0f%%)   Menu: Ctrl-%c   %s",
		cf_speed_ratio, cf_target_speed, toupper((unsigned char)cf_esc_char),
		cf_trace_enabled ? "TRACE" : "");
	menu_set_status(status);
}

static void config_update() {

	menu_status_t status;
	int i, n;

	get_leds(&status);
	update_window_status(&status);

        snprintf(line, MAXLINE, "Speed: % 5.0lf%%, limit=% 4.0lf%%  Esc: C-%c  Shift:%c%c %s", 
		cf_speed_ratio, cf_target_speed,
		cf_esc_char,
		cf_shiftmap & SLINE_SHIFT_L ? 'L' : '-',
		cf_shiftmap & SLINE_SHIFT_R ? 'R' : '-',
		cf_trace_enabled ? "TRACE" : "     "
	);
	for (i = 0; i < status.num_leds; i++) {
		n = strlen(line);
		snprintf(line + n, MAXLINE - n, "  %d:%c", status.led[i].unit,
			status.led[i].state == MENU_LED_ON ? '*' : '-');
	}
        line[MAXLINE-1]=0;
        video_set_status_line(line);
}

void config_set_esc_char(char c) {

	cf_esc_char = c;
	menu_set_esc_char(c);
}

char config_get_esc_char() {
	return cf_esc_char;
}

void config_set_speed(float hostperc, float limitperc) {

	cf_speed_ratio = hostperc;
	cf_target_speed = limitperc;

	config_update();
}

void config_set_shift(int shiftmap) {

	cf_shiftmap = shiftmap;
}

void config_toggle_trace() {
	cf_trace_enabled = !cf_trace_enabled;
	cpu_set_trace(cf_trace_enabled);
}

/*************************************************************************/

/* saved options */

#define	MAX_SAVED	16
#define	MAX_PATH	1024

static const config_saved_t *saved_list[MAX_SAVED];
static int num_saved = 0;
static char saved_path[MAX_PATH];	/* file name, empty if there is none */
static int saved_ignore = 0;		/* --no-config */

void config_register_saved(const config_saved_t *saved) {
	if (num_saved < MAX_SAVED) {
		saved_list[num_saved++] = saved;
	} else {
		logout(4, "Too many saved options - should not happen");
	}
}

static int set_config_path(const char *path) {
	if (!*path || strlen(path) >= sizeof(saved_path)) {
		return -1;
	}
	strcpy(saved_path, path);
	return 0;
}

static int set_config_ignore(const char *par) {
	saved_ignore = 1;
	return 0;
}

/* default is ~/.config/xcbm/<emuname>.conf */
static void default_path(const char *emuname) {
	const char *dir = getenv("XDG_CONFIG_HOME");
	const char *sub = "";
	int n;

	if (!dir || !*dir) {
		dir = getenv("HOME");
		sub = "/.config";
	}
	if (!dir || !*dir) {
		return;
	}
	n = snprintf(saved_path, sizeof(saved_path), "%s%s/xcbm/%s.conf", dir, sub, emuname);
	if (n >= (int)sizeof(saved_path)) {
		saved_path[0] = 0;
	}
}

static void reset_options(void) {
	int i;

	for (i = 0; i < num_saved; i++) {
		saved_list[i]->reset();
	}
}

/*
 * Load the options. Returns the number of lines with errors, or -1 (and errno)
 * if the file cannot be read. With verbose set, the errors are printed.
 */
static int load_options(const char *path, int verbose) {
	FILE *fp;
	char *buf = NULL;
	size_t buflen = 0;
	int lineno = 0;
	int errors = 0;
	int i;

	fp = fopen(path, "r");
	if (!fp) {
		return -1;
	}
	reset_options();

	while (getline(&buf, &buflen, fp) >= 0) {
		char *value;

		lineno++;
		buf[strcspn(buf, "\r\n")] = 0;
		if (!buf[0] || buf[0] == '#') {
			continue;
		}
		value = strchr(buf, '=');
		if (value) {
			*value++ = 0;
			for (i = 0; i < num_saved; i++) {
				if (!strcmp(saved_list[i]->name, buf)) {
					break;
				}
			}
			if (i < num_saved && saved_list[i]->load(value) == 0) {
				continue;
			}
		}
		errors++;
		logout(1, "%s: invalid option in line %d", path, lineno);
		if (verbose) {
			fprintf(stderr, "%s: ignoring invalid option in line %d\n", path, lineno);
		}
	}
	free(buf);
	fclose(fp);
	logout(0, "Loaded options from %s", path);
	return errors;
}

/* create the directories of the file */
static void make_dirs(void) {
	char dir[MAX_PATH];
	char *p;

	strcpy(dir, saved_path);
	for (p = dir + 1; (p = strchr(p, '/')); p++) {
		*p = 0;
		mkdir(dir, 0777);	/* any problem shows up in fopen() */
		*p = '/';
	}
}

/* write all options and close the file. Returns 0 if ok, or an errno */
static int write_options(FILE *fp) {
	int i, err;

	fprintf(fp, "# saved from the emulator menu\n");
	for (i = 0; i < num_saved; i++) {
		saved_list[i]->save(fp, saved_list[i]->name);
	}
	err = ferror(fp) ? EIO : 0;
	if (fclose(fp) && !err) {
		err = errno;
	}
	return err;
}

/* returns 0 if ok, or -1 and errno */
static int save_saved(void) {
	char tmp[MAX_PATH + 8];
	FILE *fp;
	int err;

	make_dirs();

	/* never leave an incomplete file behind */
	snprintf(tmp, sizeof(tmp), "%s.tmp", saved_path);
	fp = fopen(tmp, "w");
	if (!fp) {
		return -1;
	}
	err = write_options(fp);
	if (!err && rename(tmp, saved_path)) {
		err = errno;
	}
	if (err) {
		remove(tmp);
		errno = err;
		return -1;
	}
	logout(0, "Saved options to %s", saved_path);
	return 0;
}

/*
 * Restart from the menu: this runs the emulator again with the same command
 * line. The current settings, saved or not, are passed on in a temporary file
 * and override both the saved options and the command line.
 */

#define	RESTART_ENV	"XCBM_RESTART"

static char **restart_argv = NULL;	/* command line */
static int restarting = 0;

/*
 * Exit handler. As the first one that is registered, this runs after all the others,
 * i.e. when the window, the terminal, real USB devices etc. are given back
 */
static void restart_exec(void) {
	int fd;

	if (!restarting) {
		return;
	}
	fflush(NULL);
	/* what is still open must not be inherited */
	for (fd = 3; fd < 1024; fd++) {
		int flags = fcntl(fd, F_GETFD);
		if (flags >= 0) {
			fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
		}
	}
	execvp(restart_argv[0], restart_argv);

	fprintf(stderr, "Cannot restart %s: %s\n", restart_argv[0], strerror(errno));
	remove(getenv(RESTART_ENV));
}

/* after the command line has been evaluated */
static void restart_load(void) {
	const char *path = getenv(RESTART_ENV);

	if (path) {
		load_options(path, 1);
		remove(path);
		unsetenv(RESTART_ENV);
	}
}

/* only returns if there is an error (errno) */
static void restart(void) {
	char path[MAX_PATH];
	const char *dir = getenv("TMPDIR");
	FILE *fp;
	int fd, err;

	if (snprintf(path, sizeof(path), "%s/xcbmXXXXXX", dir && *dir ? dir : "/tmp") >= (int)sizeof(path)) {
		errno = ENAMETOOLONG;
		return;
	}
	fd = mkstemp(path);
	if (fd < 0) {
		return;
	}
	fp = fdopen(fd, "w");
	err = fp ? write_options(fp) : errno;
	if (!err && setenv(RESTART_ENV, path, 1)) {
		err = errno;
	}
	if (err) {
		remove(path);
		errno = err;
		return;
	}
	logout(0, "Restarting the emulator");
	restarting = 1;
	exit(0);
}

void config_load_saved(const char *emuname, int argc, char *argv[]) {
	int i;

	restart_argv = argv;

	default_path(emuname);

	/* the command line is evaluated later, but these are needed now */
	for (i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--config=", 9)) {
			set_config_path(argv[i] + 9);
		} else if (!strcmp(argv[i], "--no-config")) {
			saved_ignore = 1;
		}
	}
	if (!saved_ignore && saved_path[0] && load_options(saved_path, 1) < 0 && errno != ENOENT) {
		fprintf(stderr, "Cannot read saved options from %s: %s\n", saved_path, strerror(errno));
	}
}

static void save_trace(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, cf_trace_enabled ? "on" : "off");
}

static int load_trace(const char *value) {
	int on = !strcmp(value, "on");

	if (!on && strcmp(value, "off")) {
		return -1;
	}
	if (on != cf_trace_enabled) {
		config_toggle_trace();
	}
	return 0;
}

/* must be a character that has a control code */
static int check_esc_char(const char *par) {
	return par[0] < '@' || par[0] > 'z' || par[0] == '`' || par[1] != 0;
}

static void reset_trace(void) {
	load_trace("off");
}

static void reset_esc_char(void) {
	config_set_esc_char('p');
}

static void save_esc_char(FILE *fp, const char *name) {
	fprintf(fp, "%s=%c\n", name, cf_esc_char);
}

static int load_esc_char(const char *value) {
	if (check_esc_char(value)) {
		return -1;
	}
	config_set_esc_char(value[0]);
	return 0;
}

static int set_status_line(const char *value) {
	int on = !strcmp(value, "on");

	if (!on && strcmp(value, "off")) {
		return -1;
	}
	cf_status_line = on;
	return 0;
}

static void save_status_line(FILE *fp, const char *name) {
	fprintf(fp, "%s=%s\n", name, cf_status_line ? "on" : "off");
}

static void reset_status_line(void) {
	cf_status_line = 1;
}

static const config_saved_t saved_status_line = { "status-line", save_status_line, set_status_line, reset_status_line };
static const config_saved_t saved_trace = { "trace-mode", save_trace, load_trace, reset_trace };
static const config_saved_t saved_esc_char = { "escape-char", save_esc_char, load_esc_char, reset_esc_char };

/*************************************************************************/

static char message[MENU_COLS * 2];

void config_message(const char *format, ...) {
	va_list args;

	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
}

static int cmd_trace(int arg) {
	config_toggle_trace();
	return CFG_STAY;
}

static const char *value_trace(int arg) {
	return cf_trace_enabled ? "on" : "off";
}

static int cmd_status_line(int arg) {
	cf_status_line = !cf_status_line;
	return CFG_STAY;
}

static const char *value_status_line(int arg) {
	return cf_status_line ? "on" : "off";
}

static int cmd_reset(int arg) {
	cpu_res();
	return CFG_LEAVE;
}

static int cmd_mon(int arg) {
	mon_request();
	return CFG_LEAVE;
}

static int cmd_continue(int arg) {
	return CFG_LEAVE;
}

static int cmd_view(int arg) {
	menu_view();
	return CFG_STAY;
}

static int cmd_exit(int arg) {
	exit(0);
	return CFG_LEAVE;
}

static int cmd_save(int arg) {
	if (!saved_path[0]) {
		config_message("Cannot save: HOME is not set, use --config=<file>");
	} else if (save_saved()) {
		config_message("Cannot save to %s: %s", saved_path, strerror(errno));
	} else {
		config_message("Saved to %s", saved_path);
	}
	return CFG_STAY;
}

static int cmd_restore(int arg) {
	int errors = saved_path[0] ? load_options(saved_path, 0) : -1;

	if (errors < 0) {
		config_message("No saved options in %s", saved_path);
	} else if (errors) {
		config_message("Restored, but ignored %d invalid line(s) in %s", errors, saved_path);
	} else {
		config_message("Restored from %s", saved_path);
	}
	return CFG_STAY;
}

static int cmd_defaults(int arg) {
	reset_options();
	config_message("All settings are reset to the defaults, and the breakpoints deleted. "
		"Not saved yet (s to save, l to get the saved ones back).");
	return CFG_STAY;
}

int config_cmd_restart(int arg) {
	restart();
	config_message("Cannot restart: %s", strerror(errno));
	return CFG_STAY;
}

/* table of menu entries; table ends with NULL option */
static cfgmode_t cmds[] = {
	{ "t",		cmd_trace, 	"Trace mode (output in log file)", value_trace },
	{ "c",		cmd_continue,	"Continue the emulation" },
	{ "v",		cmd_view,	"View the screen of the emulated machine (any key: back)" },
	{ "m",		cmd_mon, 	"Enter the machine language monitor" },
	{ "r",		config_cmd_restart,	"Restart the emulator with the current settings" },
	{ "z",		cmd_reset, 	"Reset only the emulated CPU (memory is kept)" },
	{ "s",		cmd_save,	"Save the system options, incl. hardware and breakpoints" },
	{ "l",		cmd_restore,	"Load (restore) the saved system options" },
	{ "R",		cmd_defaults,	"Reset the settings to the defaults" },
	{ "x",		cmd_exit, 	"Exit the emulator" },
	{ NULL }
};

/* only if there is a display window */
static cfgmode_t window_cmds[] = {
	{ "b",		cmd_status_line, "Status line at the bottom of the window", value_status_line },
	{ NULL }
};

/* additional commands of a specific emulator */
#define	MAX_TABLES	12
static cfgmode_t *tables[MAX_TABLES] = { cmds };
static int num_tables = 1;

void config_register_cmds(cfgmode_t *cmds) {
	if (num_tables < MAX_TABLES) {
		tables[num_tables++] = cmds;
	}
}

/*************************************************************************/

#define	MENU_MAX_ITEMS	17	/* as many as fit on the screen */
#define	MENU_FIRST_ROW	1
#define	MENU_VALUE_COL	60

/* menu items, first the settings, then the actions */
static cfgmode_t *items[MENU_MAX_ITEMS];
static int num_items;
static int num_settings;
static cfgmode_t *submenu;		/* the entry that opened this menu, or NULL */

static int is_setting(cfgmode_t *p) {
	return p->value || p->sub;
}

static void add_items(cfgmode_t *p, int settings) {
	for (; p->opts; p++) {
		if (is_setting(p) == settings && num_items < MENU_MAX_ITEMS) {
			items[num_items++] = p;
		}
	}
}

static void collect_items(void) {
	int settings, i;

	num_items = 0;
	for (settings = 1; settings >= 0; settings--) {
		if (submenu) {
			add_items(submenu->sub, settings);
		} else {
			for (i = 0; i < num_tables; i++) {
				add_items(tables[i], settings);
			}
		}
		if (settings) {
			num_settings = num_items;
		}
	}
}

static void draw_menu(int selected) {
	menu_screen_t scr;
	char buf[MENU_COLS + 1];
	menu_status_t status;
	int i;
	int row = MENU_FIRST_ROW;
	int esc = toupper((unsigned char)cf_esc_char);

	/* shows what has just been changed */
	get_leds(&status);
	update_window_status(&status);

	menu_clear(&scr, MENU_ROWS, MENU_COLS);

	snprintf(buf, sizeof(buf), "Emulator menu%s%s", submenu ? " - " : "", submenu ? submenu->desc : "");
	menu_text(&scr, 0, 1, MENU_NORMAL, buf);
	menu_text(&scr, 0, MENU_COLS - 18, MENU_NORMAL, "emulation paused");
	if (!submenu) {
		snprintf(buf, sizeof(buf), "Speed: %.0f%% (limit %.0f%%)", cf_speed_ratio, cf_target_speed);
		menu_text(&scr, 0, 26, MENU_NORMAL, buf);
	}
	menu_row_attr(&scr, 0, MENU_REVERSE);

	menu_text(&scr, row++, 1, MENU_BOLD, "Settings");
	for (i = 0; i < num_items; i++) {
		if (i == num_settings) {
			row++;
			menu_text(&scr, row++, 1, MENU_BOLD, "Actions");
		}
		snprintf(buf, sizeof(buf), "%c   %s", items[i]->opts[0], items[i]->desc);
		menu_text(&scr, row, 4, MENU_NORMAL, buf);
		if (items[i]->value) {
			menu_text(&scr, row, MENU_VALUE_COL, MENU_BOLD, items[i]->value(items[i]->arg));
		} else if (items[i]->sub) {
			menu_text(&scr, row, MENU_VALUE_COL, MENU_BOLD, "...");
		}
		if (i == selected) {
			menu_row_attr(&scr, row, MENU_REVERSE);
		}
		row++;
	}

	/* up to two rows */
	menu_text(&scr, MENU_ROWS - 3, 1, MENU_BOLD, message);
	if (strlen(message) > MENU_COLS - 2) {
		menu_text(&scr, MENU_ROWS - 2, 1, MENU_BOLD, message + MENU_COLS - 1);
	}

	snprintf(buf, sizeof(buf), "Key of an entry, or cursor keys and Return.  %sCtrl-%c: continue",
		submenu ? "Esc: back  " : "", esc);
	menu_text(&scr, MENU_ROWS - 1, 1, MENU_NORMAL, buf);
	menu_row_attr(&scr, MENU_ROWS - 1, MENU_REVERSE);

	menu_show(&scr);
}

static void run_menu(void) {

	static int window_registered = 0;

	int leave = 0;
	int selected;
	int i, c;

	logout(1, "escape: Entering menu");

	if (menu_has_display() && !window_registered) {
		config_register_cmds(window_cmds);
		window_registered = 1;
	}
	submenu = NULL;
	message[0] = 0;
	collect_items();
	selected = num_settings;	// continue

	menu_open();

	while (!leave) {
		draw_menu(selected);

		c = menu_getkey();
		message[0] = 0;

		// Ctrl-P again
		if (c == (config_get_esc_char() & 0x1f)) {
			break;
		}

		i = -1;
		switch (c) {
		case 27:
			if (!submenu) {
				leave = 1;
				break;
			}
			// back, to the entry that opened the submenu
			c = submenu->opts[0];
			submenu = NULL;
			collect_items();
			for (selected = num_items - 1; selected > 0; selected--) {
				if (items[selected]->opts[0] == c) {
					break;
				}
			}
			break;
		case KEY_UP:
			selected = (selected + num_items - 1) % num_items;
			break;
		case KEY_DOWN:
			selected = (selected + 1) % num_items;
			break;
		case '\r':
		case '\n':
		case KEY_ENTER:
		case ' ':
			i = selected;
			break;
		default:
			if (c <= 32 || c >= 127) {
				break;
			}
			for (i = num_items - 1; i >= 0; i--) {
				if (strchr(items[i]->opts, c)) {
					break;
				}
			}
		}
		if (i >= 0) {
			selected = i;
			if (items[i]->sub) {
				submenu = items[i];
				collect_items();
				selected = 0;
			} else {
				leave = items[i]->cmd(items[i]->arg) == CFG_LEAVE;
			}
		}
	}

	menu_close();
}

/*************************************************************************/

/* get an escaped character from the keyboard */
int esc_getch() {

	int c;

	// escape key in the display window
	if (menu_requested()) {
		run_menu();
		return ERR;
	}

	c = getch();

	if (c != (config_get_esc_char() & 0x1f)) {
		return c;
	}

	run_menu();

	return ERR;
}

/* ------------------------------------------------------------------- */

static int config_set_esc_char_param(const char *par) {
	if (check_esc_char(par)) {
		printf("Escape character must be a single letter or one of @[\\]^_\n");
		return -1;
	}
	config_set_esc_char(par[0]);
	return 0;
}

static int config_set_trace_mode_param(const char *par) {
	config_toggle_trace();
	return 0;
}

static int set_status_line_param(const char *par) {
	if (set_status_line(par)) {
		printf("The status line must be 'on' or 'off'\n");
		return -1;
	}
	return 0;
}

static int show_usage(const char *par) {
	usage();
	return 0;
}

static config_t config_pars[] = {
	{ "trace-mode", 't', NULL, config_set_trace_mode_param, "Toggle trace mode (defaults to off)" },
	{ "escape-char", 'e', "char", config_set_esc_char_param, "set Ctrl-char to open the emulator menu, in terminal and window (defaults to 'p')" },
	{ "config", 0, "file", set_config_path, "file for the options saved from the emulator menu (default ~/.config/xcbm/<emulator>.conf)" },
	{ "no-config", 0, NULL, set_config_ignore, "do not load the saved options" },
	{ "status-line", 0, "on|off", set_status_line_param, "status line at the bottom of the display window (defaults to on)" },
	{ "help", '?', NULL, show_usage, "Show this help" },
	{ NULL }
};

void config_init() {

	atexit(restart_exec);

	config_register(config_pars);
	config_register_saved(&saved_trace);
	config_register_saved(&saved_esc_char);
	config_register_saved(&saved_status_line);
	mon_config_init();

	cpu_set_trace(0);
}

