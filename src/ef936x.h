/*
 * Drawing engine compatible with the Thomson EF9365 / EF9366 graphic display processors,
 * as in the FPGA (fpga/vhdl/EF936x.vhd, and "Drawing engine" in fpga/VIDEO.md).
 *
 * Registers 0-15 are those of the chip, 16-31 are the extensions (r80-r95 of the Viccy).
 * It only draws; the picture is displayed by the video controller.
 */

/*
 * clock: current time, in units of the 54 MHz clock, counted together with the clock of the
 * alarm context. irq: called when the interrupt output changes.
 * vram: 512k. This also resets all registers.
 */
void ef936x_init(alarm_context_t *actx, uchar *vram,
		unsigned long long (*clock)(void), void (*irq)(int active));

/* the upper 512k of the video RAM (bank bit 3), or NULL */
void ef936x_set_ext_ram(uchar *xvram);

void ef936x_wr(unsigned int reg, uchar val);
/* reading register 0 (STATUS) clears the interrupts, a peek does not */
uchar ef936x_rd(unsigned int reg);
uchar ef936x_peek(unsigned int reg);

/* clear the interrupts, the same as reading STATUS */
void ef936x_clear_irq(void);
int ef936x_irq(void);

/* vertical blanking: 1 above and below the display window */
void ef936x_set_vblank(int active);

/*
 * HSG card: XOR drawing (in addition to register 21), and draw in the other 16k page
 */
void ef936x_set_mode(int xor, int page);

/* where the bitmap is, for the display: registers 16 and 17, and whether it is an EF9366 */
uchar ef936x_base(void);
uchar ef936x_bank(void);
int ef936x_is_9366(void);
/* the byte that was read with command $0f */
uchar ef936x_data(void);
