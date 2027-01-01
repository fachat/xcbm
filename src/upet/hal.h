#ifndef UPET_HAL_H
#define UPET_HAL_H

/*
 * HAL PCG-6500 programmable character generator, as in the FPGA (HalPcg.vhd).
 * See "HAL PCG-6500" in fpga/VIDEO.md and the manual.
 *
 * $e801 in register bank $fc, bit 1, switches it on (only with the drawing
 * engine, -H HSG, as the register bank only exists then). While it is on, the
 * user port protocol of the card is decoded from the port A pins of the VIA,
 * each byte is written to the copy of the character set in block 1 of the
 * video RAM ($082000, normal and inverted), and the video controller takes
 * its characters from that block.
 */

void hal_set_enable(uchar val);		/* the value written to $e801 (bit 1) */
int hal_is_enabled(void);

/* levels of the port A pins of the user port VIA (from piavia) */
void hal_pa(uchar pa);

/* the 8k block of the character set copy in the video RAM */
#define	HAL_BLOCK	1

#endif
