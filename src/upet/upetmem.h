
/* use a 4M mapping, so $40xxxx wraps to zero again, but without bank
   mapping. The CPU banks repeat every 1M, except for the extended RAM of
   the Ultra-CPU 3.0A in banks $20-$2f (-H EXTRAM) */

#define	UPETPAGES	1024		/* 4M */
#define	UPETPAGESMASK	0x3fffff	/* 4M */

void mem_set_map(byte b);
void mem_set_bank(byte b);
/* is an access to this CPU address a CS/A bus (1 MHz) access? */
int mem_is_bus(unsigned int addr);
byte mem_get_bank(void);
/* LOW32KFONLY: restrict the $e802 low 32k mapping to the 16 Fast RAM pages */
void mem_set_low32k_fonly(int flag);
int mem_get_low32k_fonly(void);
/* $e80b: high 32k bank, same values as $e802; reset value $01 */
void mem_set_hibank(byte b);
byte mem_get_hibank(void);
/* old FPGA / CPLD: no $e80b, the upper 32k of bank 0 is always page $01 */
void mem_set_no_hibank(int flag);
int mem_has_hibank(void);
void mem_set_vidblk(byte b);
void mem_set_vctrl(byte b);
/* emulate the CPLD Micro-PET: video control at $e800, no colour RAM */
void mem_set_cpld(int flag);
uchar *mem_video_ram(void);
/* -H EXTRAM: extended RAM of the Ultra-CPU 3.0A in banks $20-$2f, and
   pages $40-$5f of $e802 / $e80b */
void mem_set_extram(int flag);
int mem_get_extram(void);
uchar *mem_ext_ram(int video);
/* registers of the HSG card at $af00-$afff in bank 0, see hsg.h */
void mem_set_hsg(int flag);


