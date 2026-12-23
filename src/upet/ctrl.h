

/* write control ports e800-e807, and e80b (high 32k bank) */
void ctrl_wr(scnt adr, scnt val);

/* read control ports e800-e807, and e80b (high 32k bank) */
scnt ctrl_rd(scnt adr);

/* is $e8xx one of the control ports (e800-e807, and e80b if present)? */
int ctrl_is_reg(scnt adr);

/* emulate the CPLD Micro-PET (-H CPLD) */
void ctrl_set_cpld(int flag);
