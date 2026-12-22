

typedef struct CPU {
                const char      *name;

                BUS             *bus;

                saddr           pc;
                saddr           mask;

                scnt            sp;
                scnt            a;
                scnt            x;
                scnt            y;

                scnt            sr;

                scnt            flags;

                //alarm_context_t       actx;
                alarm_t         speed;
} CPU;
		

CPU *cpu_init(const char *name, int cyclespersec, int msperframe, int cmos, int addrmask);	/* init trap etc */

void cpu_set_speed_mode(unsigned int mode);

/* $e803 bit 7: run bogus cycles (VDA=VPA=0) at full speed in slow modes */
void cpu_set_hide_bogus(int flag);

/* enable the 13.5 MHz cycle model. is_bus() tells whether an access to the
   given (mapped) address is a CS/A bus access in sync with the 1 MHz bus.
   Without it, the CPU cycles are scaled to the 1 MHz clock by a fixed factor */
void cpu_set_cycle_model(int (*is_bus)(unsigned int address));

/* end time (in 54 MHz qclk ticks) of a CPU cycle starting at t */
unsigned long long cpu_cycle_end(unsigned long long t, int valid, int bus);
unsigned long long cpu_get_qclk(void);
/* emulated time in ns */
unsigned long long cpu_get_ns(void);

/* 12.5 MHz system (50 MHz clock, CPLD Micro-PET): 48 instead of 54 qclk per
   1 MHz bus cycle and peripheral clock tick, see ClockVGA12M.vhd */
void cpu_set_clock_12m5(int flag);

/* force all accesses to bank 0 while the CPU is in emulation mode
   (Micro-PET $e801 bit 0) */
void cpu_set_force_bank0(int flag);
int cpu_get_force_bank0(void);

/* the CPU runs in native mode */
int cpu_is_native(void);
