
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <stdlib.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "labels.h"
#include "mem.h"
#include "mon.h"
#include "menu.h"
#include "config.h"
#include "stop.h"
#include "asm6502.h"
#include "ccurses.h"
#include "labels.h"

#define	R_CONT	0
#define	R_QUIT	1
#define	R_ERR	2
#define	R_NOPAR	3
#define	R_TRACE	4
#define	R_RET	5

#define	min(a,b)	((a)<(b)?(a):(b))

#define	MAXLEN		200

/* this should be more dynamic, but heck.... */
#define	MAXBANKS	16

typedef struct {
	const char *name;
	int (*func)(char *pars, CPU *cpu, unsigned int *default_addr);
	const char *desc;
} cmd_t;

static bank_t *banks[MAXBANKS];
static int numbanks = 0;
static bank_t *mon_bank = NULL;
static cmd_t *c = NULL;

// monitor flag
int monflag = 0;
// number of ops to trace (if monflag == MON_TRACE)
static int trace_n;

static CPU *cpu;

/**************************************************************************/

static void cmd_err(const char *msg) {
	menu_con_printf("%s", msg);
}

/**************************************************************************/
// parameter scanner

static char *scan_srbit(char *p, unsigned char *statb) {

	while (*p && !isspace(*p)) {
		switch (*p) {
		case 'x':
			*statb |= 0x10;
			p++;
			break;
		case 'm':
			*statb |= 0x20;
			p++;
			break;
		default:
			// ignore unknown
			p++;
		}
	}
	return p;
}

static char *scan_stat(char *p, unsigned char *statb) {

	while (*p && isspace(*p)) {
		p++;
	}

	do {
		unsigned char bits = 0;
		switch(*p) {
		case '+':
			p++;
			p = scan_srbit(p, &bits);
			*statb |= bits;
			break;
		case '-':
			p++;
			p = scan_srbit(p, &bits);
			*statb &= ~bits;
			break;
		default:
			// return, as this may be address
			goto end;
		}
	} while (true);

	end:

	return p;
}

static char *scan_name(char *p, char *buf, int len) {
	
	int i = 0;

	if (len == 0) {
		cmd_err("Short buffer in scan_name");		
		return NULL;
	}
	
	len--;

	while (*p && isspace(*p)) {
		p++;
	}

	while (p[i] && isalnum(p[i])) {
		if (i >= len) {
			cmd_err("Length overflow in scan_name");		
			return NULL;
		}
		buf[i] = p[i];
		i++;
	}
	buf[i] = 0;

	return p+i;		
}

// decimal
static char *scan_dec(char *p, unsigned int *res) {

	unsigned int r = 0;

	while (*p && isspace(*p)) {
		p++;
	}

	if (!isdigit(*p)) {
		return NULL;
	}

	while(*p && isdigit(*p)) {
		r = r*10 + (*p & 0x0f);
		p++;
	}

	*res = r;
	return p;
}


// default hex
static char *scan_addr(char *p, unsigned int *res) {

	unsigned int r = 0;
	int i;
	char tmp;

	while (*p && isspace(*p)) {
		p++;
	}

	if (isalpha(*p)) {
		i=1;
		while (isalnum(p[i])) {
			i++;
		}
		tmp = p[i];
		p[i]= 0;

		if (label_byname(p, (int*) &r) == 0) {
			p[i]=tmp;
			*res = r;
			return p+i;
		}
		p[i]=tmp;
	}

	if (*p == '.') {
		p++;
		while(*p && isdigit(*p)) {
			r = r*10 + (*p & 0x0f);
			p++;
		}
	} else {
		if (*p == '$') {
			p++;
		}

		if (!isxdigit(*p)) {
			// error
			return NULL;
		}

		while (*p && isxdigit(*p)) {
			if (isdigit(*p)) {
				r = r*16 + (*p & 0x0f);
			} else {
				r = r*16 + (*p & 0x0f) + 9;
			}
			p++;
		}
	}
	*res = r;
	return p;
}




/**************************************************************************/

static int cmd_cont(char *pars, CPU *tocpu, unsigned int *default_addr) {
	return R_RET;
}

static int cmd_quit(char *pars, CPU *tocpu, unsigned int *default_addr) {
	return R_QUIT;
}

static int cmd_bank(char *pars, CPU *tocpu, unsigned int *default_addr) {

	if (*pars && pars[0]) {
		// we have a bank parameter
		for (int i = 0; i < numbanks; i++) {
			if (!strcmp(pars, banks[i]->name)) {
				// found it
				mon_bank = banks[i];
				break;
			}
		}
	} else {
		// no bank parameter - print list of available banks
		/* preliminary */
		int i = 0;
		while(i < numbanks) {
			menu_con_printf("%s\n", banks[i]->name);
			i++;
		}
	}
	return R_CONT;
}

static void trap(CPU *tcpu, scnt addr) {
	monflag = MON_TRACE;
}

static int cmd_step(char *pars, CPU *tocpu, unsigned int *default_addr) {
	unsigned int n = 0;
	char *p = scan_dec(pars, &n);
	if (p != NULL) {
		trace_n = n;
	}
	return R_TRACE;
}

/* ------------------------------------------------------------------- */
/* breakpoints */

#define	MAXBREAKS	64
#define	NAMELEN		32

typedef struct {
	int		used;
	int		enabled;
	char		bankname[16];
	bank_t		*bank;		// NULL if not (yet) active, i.e. set as trap in the bank
	unsigned int	addr;
	char		name[NAMELEN];
	// trap of the emulator itself at the same address, which we have replaced
	void		(*old_exec)(CPU *cpu, scnt addr);
	const char	*old_name;
} break_t;

// the breakpoint number is the index + 1, and does not change
static break_t breaks[MAXBREAKS];

static bank_t *find_bank(const char *name) {
	for (int i = 0; i < numbanks; i++) {
		if (!strcmp(name, banks[i]->name)) {
			return banks[i];
		}
	}
	return NULL;
}

static void break_activate(break_t *b) {
	trap_t *old;
	bank_t *bank = find_bank(b->bankname);

	// before mon_init() the banks are not set up
	if (b->bank || !b->enabled || !mon_bank || !bank) {
		return;
	}
	b->bank = bank;
	b->addr &= bank->mapmask;
	old = bank->addtrap(bank, b->addr, trap, b->name);
	b->old_exec = old ? old->exec : NULL;
	b->old_name = old ? old->name : NULL;
	free(old);
}

static void break_deactivate(break_t *b) {
	if (!b->bank) {
		return;
	}
	free(b->bank->rmtrap(b->bank, b->addr));
	if (b->old_exec) {
		b->bank->addtrap(b->bank, b->addr, b->old_exec, b->old_name);
	}
	b->bank = NULL;
}

/* returns the breakpoint (which may already exist), or NULL if there are too many */
static break_t *break_add(const char *bankname, unsigned int addr, int enabled, const char *name) {
	break_t *b = NULL;
	bank_t *bank = find_bank(bankname);

	if (bank) {
		addr &= bank->mapmask;
	}
	for (int i = MAXBREAKS - 1; i >= 0; i--) {
		if (!breaks[i].used) {
			b = &breaks[i];
		}
	}
	for (int i = 0; i < MAXBREAKS; i++) {
		if (breaks[i].used && breaks[i].addr == addr && !strcmp(breaks[i].bankname, bankname)) {
			b = &breaks[i];
			break_deactivate(b);
			if (!*name) {
				name = NULL;	// keep it
			}
			break;
		}
	}
	if (!b) {
		return NULL;
	}
	b->used = 1;
	b->enabled = enabled;
	b->addr = addr;
	snprintf(b->bankname, sizeof(b->bankname), "%s", bankname);
	if (name) {
		snprintf(b->name, sizeof(b->name), "%s", name);
	}
	break_activate(b);
	return b;
}

static void break_delete(break_t *b) {
	break_deactivate(b);
	memset(b, 0, sizeof(*b));
}

static void break_print(break_t *b) {
	menu_con_printf("%3d  %-8s  %-4s %05x  %s\n", (int)(b - breaks) + 1,
		b->enabled ? "enabled" : "disabled", b->bankname, b->addr, b->name);
}

static int cmd_break(char *pars, CPU *tocpu, unsigned int *default_addr) {

	char *p;
	unsigned int addr;
	char name[NAMELEN];
	break_t *b;

	if (*pars) {
		// we have a break address?
		p = scan_addr(pars, &addr);
		if (p == NULL) {
			cmd_err("Missing parameters");
			return R_ERR;
		}
		p = scan_name(p, name, sizeof(name));
		if (p == NULL) {
			return R_ERR;
		}
		b = break_add(mon_bank->name, addr, 1, name);
		if (b == NULL) {
			cmd_err("Too many breakpoints");
			return R_ERR;
		}
		break_print(b);
	} else {
		int n = 0;
		for (int i = 0; i < MAXBREAKS; i++) {
			if (breaks[i].used) {
				break_print(&breaks[i]);
				n++;
			}
		}
		if (!n) {
			menu_con_printf("No breakpoints\n");
		}
	}
	return R_CONT;
}

/* call the function for the breakpoint with the number given in pars, or for "all" */
static int for_breaks(char *pars, void (*func)(break_t *b)) {

	unsigned int n;
	char *p;

	if (!strncmp(pars, "all", 3) && (!pars[3] || isspace(pars[3]))) {
		for (int i = 0; i < MAXBREAKS; i++) {
			if (breaks[i].used) {
				func(&breaks[i]);
			}
		}
		return R_CONT;
	}
	p = scan_dec(pars, &n);
	if (p == NULL) {
		cmd_err("Need the number of a breakpoint (see 'break'), or 'all'");
		return R_ERR;
	}
	// one or more numbers
	while (p) {
		if (n < 1 || n > MAXBREAKS || !breaks[n - 1].used) {
			menu_con_printf("No breakpoint %u", n);
			return R_ERR;
		}
		func(&breaks[n - 1]);
		p = scan_dec(p, &n);
	}
	return R_CONT;
}

static void break_enable(break_t *b) {
	b->enabled = 1;
	break_activate(b);
	break_print(b);
}

static void break_disable(break_t *b) {
	b->enabled = 0;
	break_deactivate(b);
	break_print(b);
}

static int cmd_enable(char *pars, CPU *tocpu, unsigned int *default_addr) {
	return for_breaks(pars, break_enable);
}

static int cmd_disable(char *pars, CPU *tocpu, unsigned int *default_addr) {
	return for_breaks(pars, break_disable);
}

static int cmd_delete(char *pars, CPU *tocpu, unsigned int *default_addr) {
	return for_breaks(pars, break_delete);
}

/* as saved option: break=<bank> <addr> on|off [<name>] */

static void save_breaks(FILE *fp, const char *optname) {
	for (int i = 0; i < MAXBREAKS; i++) {
		break_t *b = &breaks[i];
		if (b->used) {
			fprintf(fp, "%s=%s %05x %s%s%s\n", optname, b->bankname, b->addr,
				b->enabled ? "on" : "off", b->name[0] ? " " : "", b->name);
		}
	}
}

static int load_break(const char *value) {
	char bankname[16], onoff[4], name[NAMELEN] = "";
	unsigned int addr;

	if (sscanf(value, "%15s %x %3s %31s", bankname, &addr, onoff, name) < 3
		|| (strcmp(onoff, "on") && strcmp(onoff, "off"))
		|| (mon_bank && !find_bank(bankname))) {
		return -1;
	}
	return break_add(bankname, addr, !strcmp(onoff, "on"), name) ? 0 : -1;
}

static void delete_breaks(void) {
	for (int i = 0; i < MAXBREAKS; i++) {
		if (breaks[i].used) {
			break_delete(&breaks[i]);
		}
	}
}

static const config_saved_t saved_breaks = { "break", save_breaks, load_break, delete_breaks };

void mon_config_init(void) {
	config_register_saved(&saved_breaks);
}

/* ------------------------------------------------------------------- */

static int getpars(char *pars, unsigned int *from, unsigned int *to) {

	char *p;

	p = scan_addr(pars, from);

	if (p == NULL) {
		return R_CONT;
	}

	p = scan_addr(p, to);

	if (p == NULL) {
		*to = *from;
	}

	if (to < from) {
		return R_NOPAR;
	}
	return R_CONT;
}

static int getxpars(char *pars, unsigned char *statb, unsigned int *from, unsigned int *to) {

	char *p;

	p = scan_stat(pars, statb);

	return getpars(p, from, to);
}


static int trace_dis(CPU *tocpu, unsigned int addr) {
	char line[MAXLEN];
	int llen = MAXLEN;
	int l = 0;
	unsigned char statb = cpu_st(tocpu);

	l = cpu_log_short(tocpu, line, llen);
	
	char *dis = line + l - 1;
	cpu_dis(mon_bank, addr, &statb, dis, llen - l);

	// the 65816 disassembly starts with the address as well ("00/e442   ")
	if (strlen(dis) > 10 && dis[2] == '/') {
		memmove(dis, dis + 10, strlen(dis + 10) + 1);
	}

	menu_con_printf(": %05x %s\n", addr, line);

	return R_CONT;
}

unsigned char statbyte = 0x30;

static int cmd_dis(char *pars, CPU *tocpu, unsigned int *default_addr) {
	unsigned int from, to;
	int l, r;
	char line[MAXLEN];
	int llen = MAXLEN;

	to = *default_addr;
	from = to;

	if (r = getxpars(pars, &statbyte, &from, &to)) {
		return r;
	}

	if (to == from) {
		to = from + 32;
	}

	do {
		l = cpu_dis(mon_bank, from, &statbyte, line, llen);

		menu_con_printf(": %05x %s", from, line);

		menu_con_printf("\n");

		from += l;
	} while (from < to);

	*default_addr = from;

	return R_CONT;
}

static int cmd_mem(char *pars, CPU *tocpu, unsigned int *default_addr) {
	unsigned int from, to;
	char buf[16];
	int l, r;

	to = *default_addr;
	from = to;

	if (r = getpars(pars, &from, &to)) {
		return r;
	}
	if (to == from) {
		to = from + 64;
	}

	do {
		const char *thislabel = label_lookup(from);
		int i;

		l = min(16, to-from+1);

		menu_con_printf("; %-10s %05x ", thislabel == NULL ? "" : thislabel, from);

		for (i = 0; i < l; i++) {
			if (i > 0 && label_lookup(from + i)) {
				l = i;
				break;
			}
			buf[i] = mon_bank->peek(mon_bank, from + i); //getbyt(from + i);
		}
		
		for (i = 0; i < l; i++) {
			if (i == 8) menu_con_printf(" ");
			menu_con_printf(" %02x", buf[i] & 0xff);
		}
		for (; i < 16; i++) {
			if (i == 8) menu_con_printf(" ");
			menu_con_printf("   ");
		}

		menu_con_printf("  ");
		for (i = 0; i < l; i++) {
			if (i == 8) menu_con_printf(" ");
			char c = buf[i];
			if (c < 32) c |= 64;
			menu_con_printf("%c", isprint(c)?c:'.');
		}
		menu_con_printf("\n");

		from += l;
	} while (from < to);

	*default_addr = from;

	return R_CONT;
}

static int cmd_reg(char *pars, CPU *tocpu, unsigned int *default_addr) {
	char buf[100];
	menu_con_printf("   PC  AC   XR   YR   SP      NV1BDIZC\n");

	cpu_log(tocpu, buf, 100);

	menu_con_printf("%s\n", buf);

	return R_CONT;
}



static int cmd_help(char *pars, CPU *tocpu, unsigned int *default_addr);

static cmd_t cmds[] = {
	{ "mem", cmd_mem, "Show a memory dump in hex: m <from_in_hex> [<to_in_hex>]" },
	{ "dis", cmd_dis, "Disassemble a memory area: d <from_in_hex> [<to_in_hex>]" },
	{ "reg", cmd_reg, "show current set of CPU registers" },
	{ "bank", cmd_bank, "show current bank or set new one" },
	{ "break", cmd_break, "List the breakpoints, or set one in the current bank: break [<addr> [<name>]]" },
	{ "step", cmd_step, "step CPU one or more operations: s [num of ops]" },
	{ "help", cmd_help, "Show this help" },
	{ "enable", cmd_enable, "Enable breakpoints: enable <number>... | all" },
	{ "disable", cmd_disable, "Disable breakpoints, but keep them: disable <number>... | all" },
	{ "delete", cmd_delete, "Delete breakpoints: delete <number>... | all" },
	{ "x", cmd_quit, "Leave the monitor (eXit)" },
	{ "c", cmd_cont, "Leave the monitor (continue)" },
	{ NULL }
};

static int cmd_help(char *pars, CPU *tocpu, unsigned int *default_addr) {
	
	cmd_t *p = cmds;

	while (p->name) {
		menu_con_printf("%-10s: %s\n", p->name, p->desc);
		p++;
	}
	return R_CONT;
}

static cmd_t* mon_parse(char *line, char **pp) {
	
	cmd_t *c = cmds;
	*pp = NULL;

	while (c-> name != NULL) {

		int p = 0;
		// compare command name
		while (c->name[p] && c->name[p] == line[p]) {
			p++;
		}

		// end condition
		if (line[p] == 0 || isspace(line[p])) {
			// skip whitespace before parameter
			while (isspace(line[p])) {
				p++;
			}

			// found
			*pp = line+p;
			return c;
		}
		c++;
	}
	return NULL;
}

static void mon_prompt() {
	menu_con_printf("%s/%s: ", cpu_name(cpu), mon_bank->name);
}

void mon_line(CPU *tocpu) {

	char *line = NULL;
	ssize_t len = 0;
	size_t buflen = 0;
	char *p, *pp;
	int r = R_CONT;

	unsigned int default_addr = cpu_pc(cpu);

	logout(0, "Entering monitor!");
	cur_exit();

	if (monflag == MON_TRACE) {
		trace_dis(tocpu, default_addr);
		if (trace_n > 0) {
			trace_n --;
			if (trace_n > 0) {
				r = R_TRACE;
			}
		} 
	}

	monflag = 0;

	if (tocpu != NULL) {
		cpu = tocpu;
	}


	stop_ack_flag();

	// monitor loop (skipped on continuous trace)
	while ( r == R_CONT ) {

		mon_prompt();

		// from the terminal or the display window
		len = menu_con_getline(&line, &buflen);
		if (len <= 0) {
			break;
		}

		// remove trailing newline
		if (len > 0 
			&& line[len-1] == '\n') {
			len--;
			line[len] = 0;
		}

		p = line;
	
		// ignore leading whitespace	
		while (*p && isspace(*p)) { 
			p++; 	
		}

		if (*p) {
			// we can parse, so get back cmd_t and params (in pp)
			c = mon_parse(p, &pp);
		} else {
			// use previous command, but clear params (then default_addr is used where applicable)
			pp = "";
		}

		if (c != NULL) {
			r = c->func(pp, cpu, &default_addr);
		} else {
			r = R_ERR;
		}

		if (r == R_ERR) {
			menu_con_printf(" ?\r\n");
			r = R_CONT;
		}
	}

	menu_con_done();

	if (r == R_TRACE) {
		monflag = MON_TRACE;
	}
	if (r == R_QUIT) {
		exit(1);
	}
	
	if (len < 0) {
		if (errno == EINTR && stop_get_flag()) {
			// interrupted
			exit(1);
		}
	}

	if (len < 0) {
		logout(1, "Error in monitor getline: %d -> %d: %s", len, errno, strerror(errno));
	}
	
	free(line);

	cur_setup();

	stop_ack_flag();
}


/* currently only single CPU supported */
void mon_register_cpu(CPU *cpu_p) {
	cpu = cpu_p;
}

void mon_setup() {
	c = NULL;
	numbanks = 0;
	mon_bank = NULL;
}


void mon_init() {

	// set CPU bank as initial bank
	cmd_bank("cpu", NULL, 0);

	// from the saved options
	for (int i = 0; i < MAXBREAKS; i++) {
		if (breaks[i].used) {
			if (find_bank(breaks[i].bankname)) {
				break_activate(&breaks[i]);
			} else {
				logout(1, "breakpoint in unknown bank %s ignored", breaks[i].bankname);
				break_delete(&breaks[i]);
			}
		}
	}
}


void mon_register_bank(bank_t *bank) {

	int i = numbanks;

	if ((i+1) < MAXBANKS) {
		banks[i] = bank;
		numbanks = numbanks + 1;
		return;
	}

	logout(4, "Too many banks - should not happen");
	exit(1);
}


