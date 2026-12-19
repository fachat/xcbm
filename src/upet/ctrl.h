

/* write control ports e800-e807 */
void ctrl_wr(scnt adr, scnt val);

/* read control ports e800-e807 */
scnt ctrl_rd(scnt adr);

/* emulate the CPLD Micro-PET (-H CPLD) */
void ctrl_set_cpld(int flag);
