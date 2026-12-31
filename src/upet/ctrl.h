

/* write control ports e800-e807, and e80b (high 32k bank) */
void ctrl_wr(scnt adr, scnt val);

/* read control ports e800-e807, and e80b (high 32k bank) */
scnt ctrl_rd(scnt adr);

/* is $e8xx one of the control ports (e800-e807, and e80b if present)? This is
   all of $e800-$e80f if a register bank other than $ff is selected */
int ctrl_is_reg(scnt adr);

/*
 * What the identification registers (bank $00 of $e800) return: board family
 * and FPGA generation, board version (one digit per nibble), and the readable
 * text (up to CTRL_IDENT_LEN characters, upper case)
 */
#define	CTRL_IDENT_LEN	28
void ctrl_set_ident(int hwid_l, int version, const char *text);

/* emulate the CPLD Micro-PET (-H CPLD) */
void ctrl_set_cpld(int flag);
