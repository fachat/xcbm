
/* use a 2M mapping, so $f0xxxx wraps to zero again, 
   but without bank maping */

#define	UPETPAGES	512		/* 2M for now */
#define	UPETPAGESMASK	0x1fffff	/* 2M for now */

void mem_set_map(byte b);
void mem_set_bank(byte b);
/* is an access to this CPU address a CS/A bus (1 MHz) access? */
int mem_is_bus(unsigned int addr);
byte mem_get_bank(void);
/* LOW32KFONLY: restrict the $e802 low 32k mapping to the 16 Fast RAM pages */
void mem_set_low32k_fonly(int flag);
int mem_get_low32k_fonly(void);
void mem_set_vidblk(byte b);
void mem_set_vctrl(byte b);
/* emulate the CPLD Micro-PET: video control at $e800, no colour RAM */
void mem_set_cpld(int flag);
uchar *mem_video_ram(void);


