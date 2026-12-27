

#include <stdio.h>

typedef struct config_s {
	// long name of the config (used with --)
	// if NULL, ends a list of config items
	const char *lname;
	// short name of the config (used with - and in pause mode).
	// if 0 then not applicable
	const char sname;
	// if not NULL, config takes a parameter of that name that is set with the next function
	const char *param;
	// called when the parameter is evaluated; if no config param name defined, function param should be ignored
	// returns 0 if ok; if nok, error code is returned
	int (*set_param)(const char *);
	// description
	const char *desc;
} config_t;

/* configure a list of config options. Last entry in pars array has lname == NULL */
void config_register(config_t *pars);

/* entries of the emulator menu */
typedef struct cfgmode_s {
	const char	*opts;		// one or more characters that trigger the cmd
	// function to execute, gets arg. Returns CFG_STAY to stay in the menu, or CFG_LEAVE
	int		(*cmd)(int arg);
	const char	*desc;		// description of the command
	// if not NULL, this is a setting, and the function returns its current value
	const char	*(*value)(int arg);
	int		arg;
	// if not NULL, this opens another menu with these entries (cmd is not used)
	struct cfgmode_s *sub;
} cfgmode_t;

#define	CFG_STAY	0
#define	CFG_LEAVE	1

/* add commands to the menu. Last entry has opts == NULL */
void config_register_cmds(cfgmode_t *cmds);

/* menu command: restart the emulator with the current settings */
int config_cmd_restart(int arg);

/* show a message in the menu, until the next key */
void config_message(const char *format, ...);

/*
 * System options that can be saved from the menu, and are loaded again at the
 * next start. The file has one line name=value for each of them (or more, e.g.
 * for the breakpoints)
 */
typedef struct {
	const char	*name;
	// write all lines
	void		(*save)(FILE *fp, const char *name);
	// evaluate the value from a line. Returns 0 if ok; must not print anything,
	// as this is also called from the menu
	int		(*load)(const char *value);
	// set to the default. Also called before the lines are loaded
	void		(*reset)(void);
} config_saved_t;

void config_register_saved(const config_saved_t *saved);

/* load the saved options for this emulator (name for the file). To be called before
   config_parse(), so that the command line overrides the saved options */
void config_load_saved(const char *emuname, int argc, char *argv[]);

void config_print();

int config_parse(int argc, char *argv[]);

void config_init();

extern void usage();

/* -----------------------------------------------------------------------*/

void config_set_esc_char(char c);

void config_set_speed(float hostperc, float limitperc);

/* may be extended at some point */
#define	SLINE_SHIFT_R	1
#define	SLINE_SHIFT_L	2

void config_set_shift(int shiftmap);


/* get an escaped character from the keyboard */
int esc_getch();


