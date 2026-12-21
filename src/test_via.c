
/*
 * Unit tests for the VIA (via.c)
 *
 * The timer tests use the same access timing as the measurement loops of
 * the pet_viapia_tests (04-meas.i65) at 1 MHz, and compare with the first
 * values of their reference files (identical for a PET 4032 and the
 * Ultra-PET reference board).
 */

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "via.h"

char *logout_x(const char *file, int line, int level, char *format, ...) { return NULL; }

static int irq;
static void set_irq(scnt mask, uchar value) { (void)mask; irq = value; }
static int cb2_level = 1, cb2_changes;
static void cb2_out(uchar level, CLOCK clock) { (void)clock; cb2_level = level; cb2_changes++; }

static VIA v;
static BUS bus;

static void init(void)
{
	alarm_context_init(&bus.actx, "test");
	via_init(&v, &bus, "test");
	v.set_interrupt = set_irq;
	v.set_cb2_out = cb2_out;
	irq = 0;
	cb2_changes = 0;
	cb2_level = 1;
}

/* the CPU access is in the last cycle of the instruction */
static void wr(int cycles, uchar reg, uchar val)
{
	advance_clock(&bus.actx, cycles - 1);
	via_wr(&v, reg, val);
	advance_clock(&bus.actx, 1);
}

static uchar rd(int cycles, uchar reg)
{
	uchar r;
	advance_clock(&bus.actx, cycles - 1);
	r = via_rd(&v, reg);
	advance_clock(&bus.actx, 1);
	return r;
}

/*
 * meas_t1 / meas_t2: sta latch-lo (4), [lda #0 (2), sta latch-hi (4)],
 * sta counter-hi (4), ldx #0 (2), then lda counter-lo (4), sta abs,x (5),
 * inx (2), bne (3): one read every 14 cycles
 */
static void meas(int t2, uchar latch, uchar *buf, int n)
{
	int i;
	if (t2) {
		wr(4, VIA_T2LL, latch);
		wr(2 + 4, VIA_T2CH, 0);
	} else {
		wr(4, VIA_T1LL, latch);
		wr(2 + 4, VIA_T1LH, 0);
		wr(4, VIA_T1CH, 0);
	}
	advance_clock(&bus.actx, 2);
	for (i = 0; i < n; i++) {
		buf[i] = rd(4, t2 ? VIA_T2CL : VIA_T1CL);
		advance_clock(&bus.actx, 10);
	}
}

static void timers(void)
{
	/* reference: V.T2.0, V.T1.SS.0, V.T1.SS.FF (first values) */
	static const uchar t2_0[] = { 0xfb, 0xed, 0xdf, 0xd1, 0xc3, 0xb5, 0xa7, 0x99, 0x8b, 0x7d,
		0x6f, 0x61, 0x53, 0x45, 0x37, 0x29, 0x1b, 0x0d, 0xff, 0xf1 };
	uchar buf[20];
	int i;

	init();
	meas(1, 0, buf, 20);
	for (i = 0; i < 20; i++) assert(buf[i] == t2_0[i]);

	/* T1 one-shot with latch 0: the counter alternates 0 / $ffff,
	   reading every 14 cycles always gives $ff */
	init();
	meas(0, 0, buf, 20);
	for (i = 0; i < 20; i++) assert(buf[i] == 0xff);

	/* T1 sets IFR bit 6 and, when enabled, the interrupt */
	init();
	wr(4, VIA_IER, 0x80 | VIA_IM_T1);
	wr(4, VIA_T1LL, 0x10);
	wr(4, VIA_T1CH, 0);
	assert(!irq);
	advance_clock(&bus.actx, 0x20);
	assert(irq);
	assert(rd(4, VIA_IFR) == (0x80 | VIA_IM_T1));
	rd(4, VIA_T1CL);	/* clears the flag */
	advance_clock(&bus.actx, 2);
	assert(!irq);

	/* T2 one-shot interrupt (the PET burn-in "timer 2" test) */
	init();
	wr(4, VIA_IER, 0x80 | VIA_IM_T2);
	wr(4, VIA_T2LL, 0x80);
	wr(4, VIA_T2CH, 0x80);
	advance_clock(&bus.actx, 0x8070);
	assert(!irq);
	advance_clock(&bus.actx, 0x20);
	assert(irq);
	assert(rd(4, VIA_IFR) & VIA_IM_T2);
	wr(4, VIA_T2CH, 0x80);		/* writing T2CH clears it */
	advance_clock(&bus.actx, 2);
	assert(!irq);
}

static void edges(void)
{
	/* CB1 falling edge (PCR bit 4 = 0) sets IFR bit 4 two cycles later,
	   reading port B clears it */
	init();
	wr(4, VIA_IER, 0x80 | VIA_IM_CB1);
	via_cb1(&v, 0);
	advance_clock(&bus.actx, 4);
	assert(irq);
	assert(rd(4, VIA_IFR) & VIA_IM_CB1);
	rd(4, VIA_PRB);
	advance_clock(&bus.actx, 2);
	assert(!irq && !(rd(4, VIA_IFR) & VIA_IM_CB1));
	/* rising edge does not trigger */
	via_cb1(&v, 1);
	advance_clock(&bus.actx, 4);
	assert(!irq);

	/* port A latching on CA1 (ACR bit 0) */
	init();
	wr(4, VIA_ACR, 0x01);
	v.pa_in = 0x5a;
	via_inputs_changed(&v);
	via_ca1(&v, 0);
	advance_clock(&bus.actx, 4);
	v.pa_in = 0xa5;
	via_inputs_changed(&v);
	assert(rd(4, VIA_PRA_NHS) == 0x5a);	/* latched */
	assert(rd(4, VIA_PRA) == 0x5a);		/* clears CA1 flag */
	assert(rd(4, VIA_PRA) == 0xa5);		/* transparent again */
}

static void shift_register(void)
{
	int i, bits = 0;

	/* mode 4: shift out free running under T2, $55 repeats on CB2 */
	init();
	wr(4, VIA_T2LL, 3);
	wr(4, VIA_ACR, 4 << 2);
	wr(4, VIA_SR, 0x55);
	for (i = 0; i < 2000; i++) {
		advance_clock(&bus.actx, 1);
	}
	assert(cb2_changes > 100);
	assert(!(rd(4, VIA_IFR) & VIA_IM_SR));	/* mode 4 never sets IFR.SR */

	/* mode 7: shift out on external CB1, IFR.SR after 8 bits */
	init();
	wr(4, VIA_ACR, 7 << 2);
	wr(4, VIA_SR, 0xc3);
	advance_clock(&bus.actx, 4);
	for (i = 0; i < 8; i++) {
		via_cb1(&v, 0);
		advance_clock(&bus.actx, 4);
		bits = (bits << 1) | (via_cb2_out(&v) & 1);
		via_cb1(&v, 1);
		advance_clock(&bus.actx, 4);
	}
	assert(bits == 0xc3);
	assert(rd(4, VIA_IFR) & VIA_IM_SR);
	assert(rd(4, VIA_SR) == 0xc3);
	assert(!(rd(4, VIA_IFR) & VIA_IM_SR));
}

int main(void)
{
	timers();
	edges();
	shift_register();
	puts("VIA tests passed");
	return 0;
}
