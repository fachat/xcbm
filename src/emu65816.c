
#include 	<stdio.h>

/* from lib65816 */
#include  	"lib65816/cpu.h"
#include  	"lib65816/cpuevent.h"

#include  	"log.h"
#include  	"types.h"
#include  	"alarm.h"
#include  	"bus.h"
#include	"cpu.h"
#include	"emu65816.h"
#include	"timer.h"
#include 	"mem.h"
#include 	"speed.h"
#include 	"mon.h"
#include 	"stop.h"
#include 	"config.h"

#define	PAGES	1024	/* 4M, see UPETPAGES */
#define	MAXLINE	200

BUS		bus;
CPU		cpu;

memmap_t cpumap[PAGES];

void struct2cpu(CPU*);
void cpu2struct(CPU*);

int	hnmi=0;
int	hirq=0;

typedef void (*sim_f)();

int	xxmode =0;

uchar zero,carry,overfl,neg,irq,dez,cbrk;
int err;

static bank_t cpubank = {
	"cpu",
	add_cpu_trap,
	rm_cpu_trap,
	bank_cpu_peek,
	bank_cpu_poke,
	cpumap,
	0x1fffff
};

#define next(a)         advance_clock(&(cpu.bus->actx), (a))

const char *cpu_name(CPU *cpu) {
        return cpu->name;
}

saddr cpu_pc(CPU *cpu) {
        return cpu->pc;
}

unsigned char cpu_st(CPU *cpu) {
        return cpu->sr;
}

/*******************************************************************/

void cpu_set_trace(int flag) {
        if (flag) {
                cpu.flags |= CPUFLG_TRACE;
		CPU_setTrace(1);
        } else {
                cpu.flags &= ~CPUFLG_TRACE;
		CPU_setTrace(0);
        }
}

void cpu_set_irq(scnt int_mask, uchar flag) {
        if (((hirq & int_mask) && !flag)
                || (!(hirq & int_mask) && flag)) {
                logout(0, "set IRQ %02x to %d", int_mask, flag);
        }

        if (flag) {
                CPU_addIRQ(int_mask);
                hirq |= int_mask;
        } else {
                CPU_clearIRQ(int_mask);
                hirq &= ~int_mask;
        }
}

void cpu_set_nmi(scnt int_mask, uchar flag) {
        if (((hnmi & int_mask) && !flag)
                || (!(hnmi & int_mask) && flag)) {
                logout(0, "set NMI %02x to %d", int_mask, flag);
        }

        if (flag) {
                if (!hnmi) {
                        CPU_nmi();
                }
                hnmi |= int_mask;
        } else {
                hnmi &= ~int_mask;
        }
}

static word32 map_address(word32 address);

void cpu2struct(CPU *cpu){
	cpu->a = A.W;
	cpu->x = X.W;
	cpu->y = Y.W;
	cpu->sp = S.W;
	cpu->sr = P;
	cpu->pc = map_address(PC.A);
	// TODO: E, D, DB, high bytes
}

void struct2cpu(CPU *cpu){
	A.W = cpu->a;
	X.W = cpu->x;
	Y.W = cpu->y;
	S.W = cpu->sp;
	P = cpu->sr;
}

struct CPUEvent timer_ev;

/*
 * Cycle model (optional, see cpu_set_cycle_model()):
 *
 * The real machine runs the CPU on a 13.5 MHz memory clock, derived from a
 * 54 MHz clock (qclk). Each CPU cycle takes at least one memory clock
 * (4 qclk). At 1, 2 and 4 MHz, the phi2 high phase is stretched until the
 * next trigger slot of that speed (positions within each microsecond, in
 * qclk, see ClockVGA13M.vhd). Bogus cycles (VDA=VPA=0) either wait for a
 * slot as well, or - when "hide bogus" is set ($e803 bit 7) - run right
 * away in the time the CPU would otherwise wait. Accesses to the CS/A bus
 * (including the PET I/O chips) always run in sync with the 1 MHz bus clock.
 *
 * Each memory access is a valid cycle: the time advances to the end of that
 * cycle before the access is done, and the 1 MHz peripheral clock (alarms)
 * follows. The other cycles of an instruction are bogus cycles; they are
 * placed just before the last valid cycle where possible (see below), the
 * rest at the end of the instruction (timer_handler()).
 */
#define	QCLK_PER_CYCLE	4

/*
 * qclk per 1 MHz bus cycle (and per tick of the peripheral clock that drives
 * the alarms): 54 for the 54 MHz clock (ClockVGA13M.vhd), or 48 for the
 * 50 MHz clock of the 12.5 MHz system (ClockVGA12M.vhd, CPLD Micro-PET),
 * where the "1 MHz" bus clock actually runs at 50/48 = 1.0417 MHz.
 */
static unsigned int qclk_per_us = 54;
#define	QCLK_PER_US	qclk_per_us

static int (*cycle_is_bus)(unsigned int address);	/* NULL: old model (fixed scaling) */

static void cycle_access(unsigned int address, int sync);

/* bogus cycle placement, see cycle_access() */
static unsigned long cyc_done;			/* cycles timed in the current dispatch */
static unsigned long insn_start;		/* cpu_cycle_count at the opcode fetch */
static int insn_acc;				/* valid cycles of the current instruction */
static int insn_key = -1;			/* opcode and mode, -1 if none */
static unsigned char valid_cycles[8 * 256];	/* learned valid cycles per opcode/mode */

static inline void log_access(word32 address, int sync) {
	if (cycle_is_bus) {
		cycle_access(address, sync);
	}
}

/* Units of 1/100 of a 1 MHz peripheral clock per CPU cycle (old model). */
static unsigned int peripheral_step = 100;
static unsigned int peripheral_fraction;

/* cycle model state */
static unsigned int speed_mode = 3;		/* $e803 bits 0-1: 0=1, 1=2, 2=4 MHz, 3=full */
static int hide_bogus;				/* $e803 bit 7 */
static unsigned long long qclk_now;		/* end of the last CPU cycle, in qclk */
static unsigned long long us_done;		/* microseconds passed on to the alarms */

/* end of a slow cycle (trigger slot + one memory clock), qclk within each us */
static const unsigned char slots13_1m[] = { 52 };
static const unsigned char slots13_2m[] = { 26, 52 };
static const unsigned char slots13_4m[] = { 12, 26, 38, 52 };
/* 12.5 MHz system: the triggers are at qclk 43/44, 19/20, 7/8 and 31/32, so
   the cycles end with the following memory clock */
static const unsigned char slots12_1m[] = { 48 };
static const unsigned char slots12_2m[] = { 24, 48 };
static const unsigned char slots12_4m[] = { 12, 24, 36, 48 };

static const unsigned char *slots_1m = slots13_1m, *slots_2m = slots13_2m, *slots_4m = slots13_4m;
static int nslots_1m = 1, nslots_2m = 2, nslots_4m = 4;

void cpu_set_clock_12m5(int flag) {
	qclk_per_us = flag ? 48 : 54;
	slots_1m = flag ? slots12_1m : slots13_1m;
	slots_2m = flag ? slots12_2m : slots13_2m;
	slots_4m = flag ? slots12_4m : slots13_4m;
}

void cpu_set_speed_mode(unsigned int mode) {
	static const unsigned int steps[] = {100, 50, 25, 8};
	speed_mode = mode & 3;
	peripheral_step = steps[speed_mode];
}

void cpu_set_hide_bogus(int flag) {
	hide_bogus = flag ? 1 : 0;
}

void cpu_set_cycle_model(int (*is_bus)(unsigned int address)) {
	cycle_is_bus = is_bus;
	cyc_done = 0;
	insn_key = -1;
}

/* first slot end at or after t */
static unsigned long long next_slot(unsigned long long t) {
	const unsigned char *slots;
	int n, i;
	unsigned long long base = t - (t % QCLK_PER_US);

	switch (speed_mode) {
	case 0: slots = slots_1m; n = nslots_1m; break;
	case 1: slots = slots_2m; n = nslots_2m; break;
	default: slots = slots_4m; n = nslots_4m; break;
	}
	for (;;) {
		for (i = 0; i < n; i++) {
			if (base + slots[i] >= t) {
				return base + slots[i];
			}
		}
		base += QCLK_PER_US;
	}
}

/*
 * end time of a CPU cycle that starts at t (end of the previous cycle)
 *   valid: 1 = VDA or VPA set, 0 = bogus cycle
 *   bus:   1 = access to the CS/A bus (1 MHz)
 */
unsigned long long cpu_cycle_end(unsigned long long t, int valid, int bus) {
	if (bus) {
		/* The bus access needs the setup phase of the 1 MHz bus cycle
		   (first 16 qclk of each us), and ends with the bus phi2. */
		unsigned long long base = t - (t % QCLK_PER_US);
		if ((t % QCLK_PER_US) < 16) {
			return base + QCLK_PER_US;
		}
		return base + 2 * QCLK_PER_US;
	}
	if (speed_mode == 3 || (!valid && hide_bogus)) {
		return t + QCLK_PER_CYCLE;
	}
	return next_slot(t + QCLK_PER_CYCLE);
}

unsigned long long cpu_get_qclk(void) {
	return qclk_now;
}

/* emulated time in ns (from the system clock count). The system clock is
   54 MHz, or 50 MHz on the CPLD Micro-PET (where a 1 MHz bus cycle is 48
   qclk, i.e. 0.96 us) */
unsigned long long cpu_get_ns(void) {
	unsigned int mhz = (QCLK_PER_US == 48) ? 50 : 54;
	return qclk_now / mhz * 1000 + qclk_now % mhz * 1000 / mhz;
}

/* pass the full microseconds since the last call on to the alarms (1 MHz) */
static void advance_us(void) {
	unsigned long long us = qclk_now / QCLK_PER_US;
	if (us > us_done) {
		next(us - us_done);
		us_done = us;
	}
}

/*
 * Placement of the bogus cycles within an instruction
 *
 * The 65816 has its internal (bogus) cycles in the middle of an instruction,
 * as a first approximation just before the last valid cycle (e.g. INC dp:
 * opcode, operand, read, internal, write). The emulation does not know in
 * advance which access is the last one, so the number of valid cycles is
 * learned per opcode and CPU mode (E, M, X) on its first execution. On later
 * executions, the outstanding bogus cycles are run just before the access
 * that has the learned number. Cycles not run that way (e.g. on the first
 * execution, or when the instruction has its internal cycle after the last
 * access, like implied operations or taken branches) run at the end.
 */

static void run_bogus(long n) {
	while (n-- > 0) {
		qclk_now = cpu_cycle_end(qclk_now, 0, 0);
		cyc_done++;
	}
}

/*
 * a valid CPU cycle (memory or I/O access). The time is advanced to the end
 * of the cycle before the access is done, so that devices like the VIA timers
 * see the access at the right time (I/O accesses end with the bus phi2).
 */
static void cycle_access(unsigned int address, int sync) {
	if (sync) {
		// opcode fetch: cycles not timed yet belong to an interrupt sequence
		// before this instruction - run its bogus cycles first
		run_bogus((long)cpu_cycle_count - (long)cyc_done);
		insn_start = cpu_cycle_count;
		insn_acc = 1;
		insn_key = ((E ? 4 : 0) | ((P & 0x20) ? 2 : 0) | ((P & 0x10) ? 1 : 0)) * 256
				+ (peekbyt(address) & 0xff);
	} else if (insn_key >= 0) {
		insn_acc++;
		if (insn_acc == valid_cycles[insn_key]) {
			// last valid cycle of the instruction: bogus cycles come first
			run_bogus((long)cpu_cycle_count - (long)cyc_done - 1);
		}
	}
	qclk_now = cpu_cycle_end(qclk_now, 1, cycle_is_bus(address));
	cyc_done++;
	advance_us();
}

void timer_handler( word32 timestamp ) {

	// "enter the monitor" from the menu. The registers are consistent here, and
	// this also works while the CPU waits for an interrupt (WAI)
	if (monflag == MON_ENTER) {
		cpu2struct(&cpu);
		mon_line(&cpu);
	}

	// handle alarms. This is needed to handle the alarms that create timer
	// interrupts
	if (cycle_is_bus) {
		// remaining cycles of the instruction are bogus cycles (VDA=VPA=0)
		run_bogus((long)cpu_cycle_count - (long)cyc_done);
		if (insn_key >= 0 && insn_acc < 256) {
			valid_cycles[insn_key] = insn_acc;
		}
		insn_key = -1;
		cyc_done = 0;
		advance_us();
	} else {
		peripheral_fraction += cpu_cycle_count * peripheral_step;
		next(peripheral_fraction / 100);
		peripheral_fraction %= 100;
	}

	/* A zero-delay event is dispatched once at the next instruction boundary. */
	CPUEvent_schedule(&timer_ev, 0, timer_handler);
}

extern FILE *flog;
	
int cpu_run(void){

	struct2cpu(&cpu);

	CPUEvent_initialize();

	peripheral_fraction = 0;
	cyc_done = 0;
	insn_key = -1;
	CPUEvent_schedule(&timer_ev, 0, timer_handler);

	CPU_reset();

	CPU_setDbgOutfile(flog);

	//CPU_setTrace(1);

	CPU_run();

	return(0);
}

void cpu_res() {
	CPU_reset();
}

/*
 * "force bank 0": when set (e.g. Micro-PET $e801 bit 0) and the CPU is in
 * emulation mode, the bank byte of all addresses is ignored, i.e. all
 * accesses go to the lowest 64k. In native mode the full address is used.
 */
static int force_bank0;

void cpu_set_force_bank0(int flag) {
	force_bank0 = flag ? 1 : 0;
}

int cpu_get_force_bank0(void) {
	return force_bank0;
}

static word32 map_address(word32 address) {
	if (force_bank0 && E) {
		address &= 0xffff;
	}
	return address & cpu.mask;
}

/*
 * Breakpoints and single step. This is called with the opcode fetch, i.e. exactly
 * once for each instruction, after interrupts have been taken, and with
 * all registers (including the PC) as they are before the instruction.
 */
static void check_monitor(saddr pc) {
	void (*v)(CPU*, scnt) = trap6502(pc);

	if (v) {
		cpu2struct(&cpu);
		v(&cpu, pc);
	}
	if (is_mon()) {
		cpu2struct(&cpu);
		mon_line(&cpu);
	}
}

byte MEM_readMem(word32 address, word32 timestamp, word32 emulFlags) {
	if (emulFlags & EMUL_PIN_SYNC) {
		check_monitor(map_address(address));
	}
	log_access(map_address(address), emulFlags & EMUL_PIN_SYNC);
	byte v = getbyt(map_address(address));
	//logout(0, "readMem (%06x, masked=%06x) -> %02x", address, map_address(address), v);
	return v;
}

byte MEM_peekMem(word32 address, word32 timestamp, word32 emulFlags) {
	byte v = peekbyt(map_address(address));
	//logout(0, "peekMem (%05x) -> %02x", address, v);
	return v;
}

void MEM_writeMem(word32 address, byte b, word32 timestamp) {
	//if ((address & 0xfff) == 0) 
	//	logout(0, "writeMem (%06x, masked=%06x) -> %02x", address, map_address(address), b);
	log_access(map_address(address), 0);
	setbyt(map_address(address), b);
}

void EMUL_handleWDM(byte opcode, word32 timestamp) {
}


CPU *cpu_init(const char *n, int cyclespersec, int msperframe, int cmos, int addrmask) {

#if 0
	if (cmos) {
		simp = simcmos;
	} else {
		simp = sim;
	}
#endif

	alarm_context_init(&bus.actx, "main cpu");

	cpu.name = n;
	cpu.mask = addrmask;
	cpubank.mapmask = addrmask;	/* the monitor sees the same address space */
	cpu.bus = &bus;
	bus.cpu = &cpu;

	speed_init(&cpu.bus->actx, cyclespersec, msperframe);

	CPU_reset();

	//mycpu_reset(&cpu);

	mon_register_bank(&cpubank);

	return &cpu;
}

static bank_t *peekbank;
static unsigned char peek(int addr) {
	return peekbank->peek(peekbank, addr);
}

int cpu_log(CPU *cpu, char *line, int maxlen) {

	return CPU_log(line, maxlen);
}

int cpu_log_short(CPU *cpu, char *line, int maxlen) {

	static const char set[] = "NVMXDIZC";
	static const char clr[] = "nvmxdizc";
	char flags[9];
	int i;

	for (i = 0; i < 8; i++) {
		flags[i] = (P & (0x80 >> i)) ? set[i] : clr[i];
	}
	flags[8] = 0;

	return snprintf(line, maxlen, "A%04x X%04x Y%04x S%04x D%04x B%02x %s %c  ",
		A.W, X.W, Y.W, S.W, D.W, DB, flags, E ? 'E' : 'N');
}

// needed in lib65816 for unknown reasons (referenced as extern)
int no_io = 0;
int trace = 1;

int cpu_dis(bank_t *bank, int addr, unsigned char *stat, char *line, int maxlen) {

	peekbank = bank;

	return CPU_dis(line, maxlen, addr, stat, &peek);
}

/* the CPU runs in native mode (the Micro-PET boot code does, the PET ROMs don't) */
int cpu_is_native(void) {
	return !E;
}
