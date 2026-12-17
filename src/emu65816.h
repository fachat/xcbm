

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

/* force all accesses to bank 0 while the CPU is in emulation mode
   (Micro-PET $e801 bit 0) */
void cpu_set_force_bank0(int flag);
int cpu_get_force_bank0(void);

