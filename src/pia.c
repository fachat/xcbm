
/*
 * MOS 6520/6521 PIA
 *
 * Event driven model, with the behaviour of the VHDL PIA in
 * cbmio/petio/pia6520.vhd (which passes the pet_viapia_tests):
 *
 * - CA1/CB1 set IRQ1 on the active edge (CR bit 1: 0 = falling, 1 = rising),
 *   whether or not the interrupt is enabled (CR bit 0)
 * - CA2/CB2 as input (CR bit 5 = 0) set IRQ2 on the active edge
 *   (CR bit 4), enabled with CR bit 3
 * - reading the port data register clears IRQ1 and IRQ2
 * - CA2/CB2 as output: CR bits 5-3 = 100 handshake, 101 pulse, 11x manual.
 *   In handshake and pulse mode CA2 goes low on a read of port A, CB2 on a
 *   write to port B; in pulse mode back high after the cycle, in handshake
 *   mode with the next active CA1/CB1 edge.
 *
 * The control register holds bits 0-5; bits 6 (IRQ2) and 7 (IRQ1) are the
 * interrupt flags.
 */

#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "pia.h"
#include "cpu.h"


static void update_int(PIA *pia) {

	int irq = 0;

	if ((pia->ctrl_a & PIA_CR_IRQ1) && (pia->ctrl_a & PIA_CR_IRQ1EN)) irq = 1;
	if ((pia->ctrl_a & PIA_CR_IRQ2) && (pia->ctrl_a & PIA_CR_CX2SD)) irq = 1;
	if ((pia->ctrl_b & PIA_CR_IRQ1) && (pia->ctrl_b & PIA_CR_IRQ1EN)) irq = 1;
	if ((pia->ctrl_b & PIA_CR_IRQ2) && (pia->ctrl_b & PIA_CR_CX2SD)) irq = 1;

	if (pia->set_interrupt) {
		pia->set_interrupt(pia->int_num, irq);
	}
}

/* CA2 / CB2 output level, or PIA_CX2_INPUT */
static uchar cx2_level(uchar ctrl, uchar pulse) {
	if (!(ctrl & PIA_CR_CX2)) return PIA_CX2_INPUT;
	if (ctrl & PIA_CR_CX2OUT) return (ctrl & PIA_CR_CX2SD) ? PIA_CX2_HIGH : PIA_CX2_LOW;
	return pulse ? PIA_CX2_HIGH : PIA_CX2_LOW;
}

static void set_ca2(PIA *pia, uchar pulse) {
	uchar level;
	pia->ca2_pulse = pulse;
	level = cx2_level(pia->ctrl_a, pulse);
	if (level != pia->ca2_out) {
		pia->ca2_out = level;
		if (pia->set_ca2_out) pia->set_ca2_out(level);
	}
}

static void set_cb2(PIA *pia, uchar pulse) {
	uchar level;
	pia->cb2_pulse = pulse;
	level = cx2_level(pia->ctrl_b, pulse);
	if (level != pia->cb2_out) {
		pia->cb2_out = level;
		if (pia->set_cb2_out) pia->set_cb2_out(level);
	}
}

/* mode 10x: handshake (bit 3 = 0) or pulse (bit 3 = 1) output */
static int hs_mode(uchar ctrl) {
	return (ctrl & (PIA_CR_CX2 | PIA_CR_CX2OUT)) == PIA_CR_CX2;
}

// read/write to PIA registers by the CPU
void pia_wr(PIA *pia, uchar reg, uchar val) {

	reg = reg & 0x03;

	//logout(0, "%04x: %s write %02x to reg %02x", cpu_pc(pia->bus->cpu), pia->name, val, reg);

	switch(reg) {
	case 0:
		if (pia->ctrl_a & PIA_CR_DATA) {
			// port data register selected in CR
			pia->data_a = val;
		} else {
			// data direction register selected in CR
			pia->ddir_a = val;
		}
		if (pia->set_port_a_out) {
			pia->set_port_a_out(pia->data_a, pia->ddir_a);
		}
		break;
	case 1:
		pia->ctrl_a = (pia->ctrl_a & (PIA_CR_IRQ1 | PIA_CR_IRQ2)) | (val & 0x3f);
		// IRQ2 is only set from CA2 as input
		set_ca2(pia, hs_mode(pia->ctrl_a) ? pia->ca2_pulse : 1);
		update_int(pia);
		break;
	case 2:
		if (pia->ctrl_b & PIA_CR_DATA) {
			// port data register selected in CR
			pia->data_b = val;
			if (hs_mode(pia->ctrl_b)) {
				// CB2 goes low on a write to port B
				set_cb2(pia, 0);
				if (pia->ctrl_b & PIA_CR_CX2SD) {
					// pulse: back high after the cycle
					set_cb2(pia, 1);
				}
			}
		} else {
			// data direction register selected in CR
			pia->ddir_b = val;
		}
		if (pia->set_port_b_out) {
			pia->set_port_b_out(pia->data_b, pia->ddir_b);
		}
		break;
	case 3:
		pia->ctrl_b = (pia->ctrl_b & (PIA_CR_IRQ1 | PIA_CR_IRQ2)) | (val & 0x3f);
		set_cb2(pia, hs_mode(pia->ctrl_b) ? pia->cb2_pulse : 1);
		update_int(pia);
		break;
	}
}

uchar pia_rd(PIA *pia, uchar reg) {

	register uchar rv = 0xff;	// default if get function not set

	reg = reg & 0x03;


	switch(reg) {
	case 0:
		if (pia->ctrl_a & PIA_CR_DATA) {
			// port data register selected in CR
			if (pia->get_port_a_in) {
				rv = pia->get_port_a_in(pia->data_a);
			}
			rv = (pia->ddir_a & pia->data_a) | ((pia->ddir_a ^ 0xff) & rv);
			// reading port A clears the interrupt flags
			pia->ctrl_a &= ~(PIA_CR_IRQ1 | PIA_CR_IRQ2);
			update_int(pia);
			if (hs_mode(pia->ctrl_a)) {
				// CA2 goes low on a read of port A
				set_ca2(pia, 0);
				if (pia->ctrl_a & PIA_CR_CX2SD) {
					// pulse: back high after the cycle
					set_ca2(pia, 1);
				}
			}
		} else {
			// data direction register selected in CR
			rv = pia->ddir_a;
		}
		break;
	case 1:
		rv = pia->ctrl_a;
		break;
	case 2:
		if (pia->ctrl_b & PIA_CR_DATA) {
			// port data register selected in CR
			if (pia->get_port_b_in) {
				rv = pia->get_port_b_in(pia->data_b);
			}
			rv = (pia->ddir_b & pia->data_b) | ((pia->ddir_b ^ 0xff) & rv);
			// reading port B clears the interrupt flags
			pia->ctrl_b &= ~(PIA_CR_IRQ1 | PIA_CR_IRQ2);
			update_int(pia);
		} else {
			// data direction register selected in CR
			rv = pia->ddir_b;
		}
		break;
	case 3:
		rv = pia->ctrl_b;
		break;
	}

	//logout(0, "%04x: %s read from reg %02x as %02x", cpu_pc(pia->bus->cpu), pia->name, reg, rv);
	return rv;
}

/* is this an active transition for the edge select bit? */
static int active(uchar last, uchar flag, uchar posedge) {
	flag = !!flag;
	if (last == flag) return 0;
	return posedge ? flag : !flag;
}

// extern trigger to set CA1 / CA2 input state
void pia_ca1(PIA *pia, uchar flag) {
	//logout(0, "set pia1 CA1 to %d", flag);

	if (active(pia->last_ca1, flag, pia->ctrl_a & PIA_CR_IRQ1POS)) {
		pia->ctrl_a |= PIA_CR_IRQ1;
		update_int(pia);
		// handshake mode: CA2 back high
		if (hs_mode(pia->ctrl_a) && !(pia->ctrl_a & PIA_CR_CX2SD)) set_ca2(pia, 1);
	}
	pia->last_ca1 = !!flag;
}

void pia_ca2(PIA *pia, uchar flag) {
	if (!(pia->ctrl_a & PIA_CR_CX2)
		&& active(pia->last_ca2, flag, pia->ctrl_a & PIA_CR_CX2OUT)) {
		pia->ctrl_a |= PIA_CR_IRQ2;
		update_int(pia);
	}
	pia->last_ca2 = !!flag;
}

void pia_cb1(PIA *pia, uchar flag) {
	//logout(0, "set pia1 CB1 to %d", flag);

	if (active(pia->last_cb1, flag, pia->ctrl_b & PIA_CR_IRQ1POS)) {
		pia->ctrl_b |= PIA_CR_IRQ1;
		update_int(pia);
		// handshake mode: CB2 back high
		if (hs_mode(pia->ctrl_b) && !(pia->ctrl_b & PIA_CR_CX2SD)) set_cb2(pia, 1);
	}
	pia->last_cb1 = !!flag;
}

void pia_cb2(PIA *pia, uchar flag) {
	if (!(pia->ctrl_b & PIA_CR_CX2)
		&& active(pia->last_cb2, flag, pia->ctrl_b & PIA_CR_CX2OUT)) {
		pia->ctrl_b |= PIA_CR_IRQ2;
		update_int(pia);
	}
	pia->last_cb2 = !!flag;
}


void pia_init(PIA *p, BUS *bus, const char *name) {

	memset(p, 0, sizeof(PIA));

	p->name = name;

	p->bus = bus;

	// all Cxy are input
	p->last_ca1 = 1;
	p->last_ca2 = 1;
	p->last_cb1 = 1;
	p->last_cb2 = 1;

	p->ca2_pulse = p->cb2_pulse = 1;
	p->ca2_out = p->cb2_out = PIA_CX2_INPUT;
}
