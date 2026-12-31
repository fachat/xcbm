#ifndef UPET_HSG_H
#define UPET_HSG_H

/*
 * HSG card ("High Speed Graphics" for the CBM 8032) with the drawing engine (ef936x.c), as in
 * the FPGA. See "HSG card" in fpga/VIDEO.md
 */

/* -H HSG: the drawing engine and the card are there. This is the default */
void hsg_set_fitted(int flag);
int hsg_is_fitted(void);

/* $e801 in register bank $fc: bit 0 enables the registers of the card at $af00-$afff in
   bank 0. A write also resets its mode register */
void hsg_set_enable(uchar val);
int hsg_is_enabled(void);

/* registers of the card, $af00-$afff */
void hsg_wr(scnt addr, scnt val);
scnt hsg_rd(scnt addr);
scnt hsg_peek(scnt addr);

/* display switch: 1 = show the bitmap of the card */
int hsg_display(void);
/* the bitmap to display: address in the video RAM, and 1 for 512x256 instead of 512x512 */
unsigned int hsg_display_address(void);
int hsg_display_is_256(void);

#endif
