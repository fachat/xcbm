


/* sets the initial bank, and activates breakpoints from the saved options. To be
   called when all banks are registered, i.e. after cpu_init() */
void mon_init();

/* register the breakpoints as part of the saved options */
void mon_config_init(void);

void mon_setup();

enum mon_rc {
	CONT,
	EXIT,
	TRACE
};

enum mon_rc mon_run();


/* values of monflag, checked by the CPU emulation before each instruction */
#define	MON_ENTER	1	/* enter the monitor */
#define	MON_TRACE	2	/* breakpoint or single step: also show the instruction */

extern int monflag;

/* enter the monitor before the next instruction */
static inline void mon_request() {
	monflag = MON_ENTER;
}

static inline int is_mon() {
	return monflag;
}

void mon_register_cpu(CPU *cpu);

void mon_register_bank(bank_t *bank);

/* switch monitor to the given CPU if not NULL */
void mon_line(CPU *cpu);

