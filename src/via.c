
/*
 * MOS 6522 VIA
 *
 * Cycle exact model, translated from the VHDL VIA in cbmio/petio/via6522*.vhd
 * (based on the VIA by Gideon Zweijtzer, reworked for the CS/A PETIO board),
 * which passes the pet_viapia_tests on the reference hardware.
 *
 * Each bus cycle (phi2 cycle) is simulated with its rising and its falling
 * edge, just like the VHDL. Every VHDL register is a field in via_state_t;
 * on each edge the new values are computed from a copy of the old ones, so
 * all registers change at the same time, as in hardware.
 *
 * The VIA is not stepped all the time: it catches up with the current bus
 * cycle when the CPU accesses it, when one of its inputs changes, and when
 * an alarm fires because an enabled interrupt may become active.
 *
 * A CPU access happens in the bus cycle given by the alarm clock. The
 * address and read/write lines are valid for the whole cycle, the data
 * written is taken at the falling edge, and the data read is the value
 * between the rising and the falling edge.
 */

#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "via.h"
#include "cpu.h"

#define	LATCH_RESET	0x5550

/* a CPU access in the current cycle */
typedef struct {
	int ren, wen;
	uchar addr;
	uchar data;
} access_t;

static const access_t no_access = { 0, 0, 0xff, 0 };

static int acc(const access_t *a, uchar addr) {
	return (a->ren || a->wen) && a->addr == addr;
}

/* --------------------------------------------------------------------------
 * combinational signals
 */

static uchar sm(const via_state_t *s) { return (s->acr >> 2) & 7; }
static uchar serport_en(const via_state_t *s) { return (s->acr >> 4) & 1; }

/* the shift register drives CB1 (internal shift clock) */
static uchar ser_cb1_t(const via_state_t *s) {
	uchar m = sm(s);
	return !(m == 0 || (m & 3) == 3);
}

static uchar sclk_next(const via_state_t *s) {
	return s->sclk_latch | !s->sr_run;
}

/* CB1 as seen by the VIA (its own output when it drives it) */
static uchar cb1_c(const VIA *via, const via_state_t *s) {
	return ser_cb1_t(s) ? sclk_next(s) : via->cb1_in;
}

static uchar hs_cb2_o(const via_state_t *s) {
	switch ((s->pcr >> 5) & 3) {
	case 0: return s->cb2_handshake_o;
	case 1: return s->cb2_pulse_o;
	case 2: return 0;
	default: return 1;
	}
}

static uchar ca2_o(const via_state_t *s) {
	switch ((s->pcr >> 1) & 3) {
	case 0: return s->ca2_handshake_o;
	case 1: return s->ca2_pulse_o;
	case 2: return 0;
	default: return 1;
	}
}

static uchar cb2_t(const via_state_t *s) {
	return serport_en(s) ? ((s->acr >> 4) & 1) : ((s->pcr >> 7) & 1);
}

static uchar cb2_o(const via_state_t *s) {
	return serport_en(s) ? s->ser_cb2_o : hs_cb2_o(s);
}

/* CB2 as seen by the VIA */
static uchar cb2_c(const VIA *via, const via_state_t *s) {
	return cb2_t(s) ? cb2_o(s) : via->cb2_in;
}

/* CA2 as seen by the VIA */
static uchar ca2_c(const VIA *via, const via_state_t *s) {
	return ((s->pcr >> 3) & 1) ? ca2_o(s) : via->ca2_in;
}

static uchar pins_a(const VIA *via, const via_state_t *s) {
	return (s->pra & s->ddra) | (via->pa_in & ~s->ddra);
}

static uchar pb_out(const via_state_t *s) {
	uchar v = s->prb;
	if (s->acr & 0x80) v = (v & 0x7f) | (s->t1_pb7_reg ? 0x80 : 0);
	return v;
}

static uchar ddrb_eff(const via_state_t *s) {
	return s->ddrb | (s->acr & 0x80);
}

static uchar pins_b(const VIA *via, const via_state_t *s) {
	uchar d = ddrb_eff(s);
	return (pb_out(s) & d) | (via->pb_in & ~d);
}

static uchar ser_irq_flag(const via_state_t *s) { return (s->irq_flags >> 2) & 1; }
static uchar ca1_irq_flag(const via_state_t *s) { return (s->irq_flags >> 1) & 1; }
static uchar cb1_irq_flag(const via_state_t *s) { return (s->irq_flags >> 4) & 1; }

static uchar serial_event(const via_state_t *s) {
	uchar m = sm(s);
	return s->sr_done && m != 4 && ((m & 3) == 3 || s->sclo_cb1);
}

static uchar edge_event(uchar d1, uchar d2, uchar edge_select) {
	return (d1 ^ d2) & (d2 ^ edge_select) & 1;
}

static uchar irq_events(const via_state_t *s) {
	uchar ev = 0;
	uchar pcr = s->pcr;
	// CA2 and CB2 only give interrupts when they are inputs
	if (!(pcr & 0x08)) ev |= edge_event(s->ca2_d1, s->ca2_d2, (pcr >> 2) & 1) ? 0x01 : 0;
	ev |= edge_event(s->ca1_d1, s->ca1_d2, pcr & 1) ? 0x02 : 0;
	ev |= serial_event(s) ? 0x04 : 0;
	if (!(pcr & 0x80) && !serport_en(s))
		ev |= edge_event(s->cb2_d1, s->cb2_d2, (pcr >> 6) & 1) ? 0x08 : 0;
	ev |= edge_event(s->cb1_d1, s->cb1_d2, (pcr >> 4) & 1) ? 0x10 : 0;
	ev |= s->s_t2 ? 0x20 : 0;
	ev |= s->s_t1 ? 0x40 : 0;
	return ev;
}

/* --------------------------------------------------------------------------
 * rising edge of phi2 (start of the bus cycle)
 */
static void rising(VIA *via, const access_t *a) {
	const via_state_t o = via->s;
	via_state_t *s = &via->s;
	uchar m = sm(&o);
	uchar pb;
	(void) a;

	// input latches
	if (!(o.acr & 1) || !ca1_irq_flag(&o)) s->ira = pins_a(via, &o);
	pb = pins_b(via, &o);
	if (!(o.acr & 2) || !cb1_irq_flag(&o)) s->irb = pb;

	// interrupt flags
	s->irq_flags = ((o.irq_flags & ~o.irq_clr_strobe) | irq_events(&o)) & 0x7f;

	// ---- timer A
	if (o.t1_ufl_prev || o.w_t1c_h) s->t1_count = o.timer_a_latch;
	else s->t1_count = (o.t1_count_prev - 1) & 0xffff;
	s->t1_ufl = (o.t1_count_prev == 0 && !o.w_t1c_h);
	if (o.w_t1c_h) s->t1_run = 1;
	else if (o.s_t1 && !(o.acr & 0x40)) s->t1_run = 0;
	s->t1_pb7_prev = o.t1_pb7_reg;

	// ---- timer B
	{
		uchar t2l_load = (o.t2l_ufl_prev && (m == 4 || (m & 3) == 1)) || o.w_t2c_h;
		uchar lo, hi;
		s->t2_pb6_sampled = (pb >> 6) & 1;
		s->t2_pb6_fall = (o.t2_pb6_reg && !s->t2_pb6_sampled);
		lo = t2l_load ? o.timer_b_latch : (o.t2_count_next & 0xff);
		hi = o.w_t2c_h ? o.last_data : ((o.t2_count_next >> 8) & 0xff);
		s->t2_count = (hi << 8) | lo;
		s->t2h_ufl = (o.t2_count_prev == 0 && o.t2_cin && !o.w_t2c_h);
		s->t2l_ufl_reg = ((o.t2_count_prev & 0xff) == 0 && o.t2_cin && !t2l_load);
		if (o.w_t2c_h) s->t2_run = 1;
		else if (o.s_t2) s->t2_run = 0;
	}

	// ---- shift register
	{
		uchar cb1_edge = (m & 4) ? (o.cb1_l3 && !o.cb1_l2) : (o.cb1_l2 && !o.cb1_l3);
		s->cb1_l3 = o.cb1_l2;
		if (o.sr_latch_write) {
			s->sr_latch = o.sr_latch_pre;
		} else if (cb1_edge && !ser_irq_flag(&o)) {
			uchar sr_in = (m & 4) ? o.ser_cb2_o : cb2_c(via, &o);
			s->ser_cb2_o = (o.sr >> 7) & 1;
			s->sr_latch = (o.sr << 1) | ((m & 4) ? ((o.sr >> 7) & 1) : sr_in);
		} else {
			s->sr_latch = o.sr;
		}
		s->sr_shift = cb1_edge && !ser_irq_flag(&o);
		s->sclk_latch = o.sclk_toggle ? !o.sclo_cb1 : sclk_next(&o);
		if (!o.sr_run) {
			s->sr_cnt_latch = 0x1f;
		} else if (!o.sr_latch_write) {
			if (o.sr_shift)
				s->sr_cnt_latch = ((!(o.sr_cnt & 1)) << 4) | (o.sr_cnt >> 1);
			else
				s->sr_cnt_latch = o.sr_cnt;
		}
	}

	// PB7 (latch, during phi2 high)
	if (s->w_t1c_h) s->t1_pb7_reg = 0;
	else if (!(s->acr & 0x80)) s->t1_pb7_reg = 1;
	else if (s->t1_run && s->t1_ufl) s->t1_pb7_reg = !s->t1_pb7_prev;
}

/* --------------------------------------------------------------------------
 * falling edge of phi2 (end of the bus cycle)
 */
static void falling(VIA *via, const access_t *a) {
	const via_state_t o = via->s;
	via_state_t *s = &via->s;
	uchar m = sm(&o);
	uchar pcr = o.pcr;

	// edge detection
	s->ca1_d1 = via->ca1_in;
	s->ca2_d1 = ca2_c(via, &o);
	s->cb1_d1 = cb1_c(via, &o);
	s->cb2_d1 = cb2_c(via, &o);
	s->ca1_d2 = o.ca1_d1;
	s->ca2_d2 = o.ca2_d1;
	s->cb1_d2 = o.cb1_d1;
	s->cb2_d2 = o.cb2_d1;

	// CA2 / CB2 handshake and pulse outputs
	if (via->ca1_in == (pcr & 1)) s->ca2_handshake_o = 1;
	else if (acc(a, 1)) s->ca2_handshake_o = 0;
	s->ca2_pulse_o = !acc(a, 1);
	if (via->cb1_in == ((pcr >> 4) & 1)) s->cb2_handshake_o = 1;
	else if (acc(a, 0)) s->cb2_handshake_o = 0;
	s->cb2_pulse_o = !acc(a, 0);

	// register writes
	if (a->wen) {
		s->last_data = a->data;
		switch (a->addr) {
		case 0x0: s->prb = a->data; break;
		case 0x1: s->pra = a->data; break;
		case 0x2: s->ddrb = a->data; break;
		case 0x3: s->ddra = a->data; break;
		case 0x4:
		case 0x6: s->timer_a_latch = (o.timer_a_latch & 0xff00) | a->data; break;
		case 0x5:
		case 0x7: s->timer_a_latch = (o.timer_a_latch & 0x00ff) | (a->data << 8); break;
		case 0x8: s->timer_b_latch = a->data; break;
		case 0xb: s->acr = a->data; break;
		case 0xc: s->pcr = a->data; break;
		case 0xe:
			if (a->data & 0x80) s->irq_mask = o.irq_mask | (a->data & 0x7f);
			else s->irq_mask = o.irq_mask & ~a->data & 0x7f;
			break;
		case 0xf: s->pra = a->data; break;
		}
	}

	// interrupt flag clear strobes
	s->irq_clr_strobe = 0;
	if (a->ren || a->wen) {
		switch (a->addr) {
		case 0x0:
			if (!(pcr & 0x20)) s->irq_clr_strobe |= VIA_IM_CB2;
			s->irq_clr_strobe |= VIA_IM_CB1;
			break;
		case 0x1:
			if (!(pcr & 0x02)) s->irq_clr_strobe |= VIA_IM_CA2;
			s->irq_clr_strobe |= VIA_IM_CA1;
			break;
		case 0x4: if (a->ren) s->irq_clr_strobe |= VIA_IM_T1; break;
		case 0x5: if (a->wen) s->irq_clr_strobe |= VIA_IM_T1; break;
		case 0x7: if (a->wen) s->irq_clr_strobe |= VIA_IM_T1; break;
		case 0x8: if (a->ren) s->irq_clr_strobe |= VIA_IM_T2; break;
		case 0x9: if (a->wen) s->irq_clr_strobe |= VIA_IM_T2; break;
		case 0xa: s->irq_clr_strobe |= VIA_IM_SR; break;
		case 0xd: if (a->wen) s->irq_clr_strobe |= a->data & 0x7f; break;
		}
	}

	// ---- timer A
	s->t1_count_prev = o.t1_count;
	s->t1_ufl_prev = o.t1_ufl;
	s->w_t1c_h = (a->wen && a->addr == 0x5);
	s->s_t1 = o.t1_run && o.t1_ufl;

	// ---- timer B
	s->t2_pb6_reg = o.t2_pb6_sampled;
	s->w_t2c_h = (a->wen && a->addr == 0x9);
	if (!(o.acr & 0x20) || o.t2_pb6_fall) {
		s->t2_cin = 1;
		s->t2_count_next = (o.t2_count - 1) & 0xffff;
	} else {
		s->t2_cin = 0;
		s->t2_count_next = o.t2_count;
	}
	s->t2_count_prev = o.t2_count;
	s->t2l_ufl_prev = o.t2l_ufl_reg;
	s->s_t2 = o.t2_run && o.t2h_ufl;

	// ---- shift register
	if (acc(a, 0xa)) s->sr_run = 1;
	else if (m == 0 || ser_irq_flag(&o)) s->sr_run = 0;
	s->cb1_l2 = cb1_c(via, &o);
	if (a->wen && a->addr == 0xa) {
		s->sr_latch_pre = a->data;
		s->sr_latch_write = 1;
	} else {
		s->sr_latch_write = 0;
	}
	s->sr = o.sr_latch;
	if (((m == 4 || (m & 3) == 1) && o.t2l_ufl_reg) || (m & 3) == 2)
		s->sclk_toggle = !ser_irq_flag(&o);
	else
		s->sclk_toggle = 0;
	s->sclo_cb1 = sclk_next(&o);
	s->sr_cnt = o.sr_cnt_latch;
	s->sr_done = ((o.sr_cnt_latch >> 2) & 1) && !((o.sr_cnt_latch >> 1) & 1);

	// PB7 latch
	if (s->w_t1c_h) s->t1_pb7_reg = 0;
	else if (!(s->acr & 0x80)) s->t1_pb7_reg = 1;
}

/* --------------------------------------------------------------------------
 * data read by the CPU (between the edges)
 */
static uchar read_reg(VIA *via, uchar addr) {
	via_state_t *s = &via->s;
	uchar v = 0xff;

	switch (addr) {
	case 0x0:
		if (!(s->acr & 2) || !cb1_irq_flag(s))
			v = (s->prb & s->ddrb) | (pins_b(via, s) & ~s->ddrb);
		else
			v = (s->prb & s->ddrb) | (s->irb & ~s->ddrb);
		if (s->acr & 0x80) v = (v & 0x7f) | (s->t1_pb7_reg ? 0x80 : 0);
		break;
	case 0x1:
	case 0xf:
		if (!(s->acr & 1) || !ca1_irq_flag(s)) v = pins_a(via, s);
		else v = s->ira;
		break;
	case 0x2: v = s->ddrb; break;
	case 0x3: v = s->ddra; break;
	case 0x4: v = s->t1_count & 0xff; break;
	case 0x5: v = s->t1_count >> 8; break;
	case 0x6: v = s->timer_a_latch & 0xff; break;
	case 0x7: v = s->timer_a_latch >> 8; break;
	case 0x8: v = s->t2_count & 0xff; break;
	case 0x9: v = s->t2_count >> 8; break;
	case 0xa: v = s->sr_latch; break;
	case 0xb: v = s->acr; break;
	case 0xc: v = s->pcr; break;
	case 0xd: v = (s->irq_flags & 0x7f) | ((s->irq_flags & s->irq_mask) ? 0x80 : 0); break;
	case 0xe: v = s->irq_mask | 0x80; break;
	}
	return v;
}

/* --------------------------------------------------------------------------
 * outputs and interrupt
 */

uchar via_pa_out(VIA *via) {
	return via->s.pra | ~via->s.ddra;
}

uchar via_pb_out(VIA *via) {
	return pb_out(&via->s) | ~ddrb_eff(&via->s);
}

int via_ca2_out(VIA *via) {
	return (via->s.pcr & 0x08) ? ca2_o(&via->s) : -1;
}

int via_cb1_out(VIA *via) {
	return ser_cb1_t(&via->s) ? sclk_next(&via->s) : -1;
}

int via_cb1_out_phi2(VIA *via) {
	via_state_t *s = &via->s;
	uchar latch;
	if (!ser_cb1_t(s)) return -1;
	// the shift clock latch is updated with the rising edge of the cycle
	latch = s->sclk_toggle ? !s->sclo_cb1 : sclk_next(s);
	return latch | !s->sr_run;
}

int via_cb2_out(VIA *via) {
	return cb2_t(&via->s) ? cb2_o(&via->s) : -1;
}

static void get_inputs(VIA *via);

static void update_outputs(VIA *via, CLOCK clk) {
	via_state_t *s = &via->s;
	uchar irq;
	int v;
	int changed = 0;

	via->busy = 1;
	if (s->pra != via->out_pa || s->ddra != via->out_ddra) {
		via->out_pa = s->pra;
		via->out_ddra = s->ddra;
		if (via->set_port_a_out) via->set_port_a_out(s->pra, s->ddra);
		changed = 1;
	}
	if (pb_out(s) != via->out_pb || ddrb_eff(s) != via->out_ddrb) {
		via->out_pb = pb_out(s);
		via->out_ddrb = ddrb_eff(s);
		if (via->set_port_b_out) via->set_port_b_out(via->out_pb, via->out_ddrb);
		changed = 1;
	}
	v = via_ca2_out(via);
	v = (v < 0) ? 1 : v;
	if (v != via->out_ca2) {
		via->out_ca2 = v;
		if (via->set_ca2_out) via->set_ca2_out(v);
		changed = 1;
	}
	v = via_cb1_out(via);
	v = (v < 0) ? 1 : v;
	if (v != via->out_cb1) {
		via->out_cb1 = v;
		if (via->set_cb1_out) via->set_cb1_out(v, clk);
		changed = 1;
	}
	v = via_cb2_out(via);
	v = (v < 0) ? 1 : v;
	if (v != via->out_cb2) {
		via->out_cb2 = v;
		if (via->set_cb2_out) via->set_cb2_out(v, clk);
		changed = 1;
	}
	via->busy = 0;

	// outputs can feed back into inputs (e.g. via the IEEE-488 bus)
	if (changed) get_inputs(via);

	irq = (s->irq_flags & s->irq_mask & 0x7f) != 0;
	if (irq != via->irq_out) {
		via->irq_out = irq;
		if (via->set_interrupt) via->set_interrupt(via->int_num, irq);
	}
}

static void get_inputs(VIA *via) {
	via->busy = 1;
	if (via->get_port_a_in) via->pa_in = via->get_port_a_in(via_pa_out(via));
	if (via->get_port_b_in) via->pb_in = via->get_port_b_in(via_pb_out(via));
	via->busy = 0;
}

/* one bus cycle */
static uchar step(VIA *via, const access_t *a, CLOCK clk) {
	uchar v = 0;
	rising(via, a);
	if (a->ren) {
		// outputs that changed with the rising edge (e.g. the shift
		// register on CB2) can be read back on the port in this cycle
		get_inputs(via);
		v = read_reg(via, a->addr);
	}
	falling(via, a);
	update_outputs(via, clk);
	return v;
}

/*
 * Is the VIA in a state that changes by itself in the next cycle,
 * apart from the timers counting down?
 */
static int pending(VIA *via) {
	via_state_t *s = &via->s;
	uchar pb6 = (pins_b(via, s) >> 6) & 1;
	// an input has changed, but has not gone through the synchronisers yet
	if (via->ca1_in != s->ca1_d1 || ca2_c(via, s) != s->ca2_d1
		|| cb1_c(via, s) != s->cb1_d1 || cb2_c(via, s) != s->cb2_d1
		|| cb1_c(via, s) != s->cb1_l2 || pb6 != s->t2_pb6_reg
		|| pb6 != s->t2_pb6_sampled || s->t2_pb6_fall)
		return 1;
	return s->irq_clr_strobe || irq_events(s)
		|| s->ca1_d1 != s->ca1_d2 || s->ca2_d1 != s->ca2_d2
		|| s->cb1_d1 != s->cb1_d2 || s->cb2_d1 != s->cb2_d2
		|| s->w_t1c_h || s->w_t2c_h || s->t1_ufl || s->t1_ufl_prev
		|| s->t2h_ufl || s->t2l_ufl_reg || s->t2l_ufl_prev
		|| s->sr_latch_write || s->sr_shift || s->sclk_toggle;
}

/*
 * Schedule the alarm for the earliest cycle in which an enabled interrupt
 * may become active (or an output may change by itself, like the shift
 * clock on CB1/CB2), so the CPU sees it in time. It may come too early,
 * then the alarm just catches up and schedules again.
 */
static void schedule(VIA *via) {
	via_state_t *s = &via->s;
	unsigned long n = 0;
	uchar want = s->irq_mask & ~s->irq_flags;
	uchar m = sm(s);

	if (pending(via)) {
		n = 1;
	} else {
		if ((want & VIA_IM_T1) && s->t1_run) {
			n = s->t1_count + 1;
		}
		if ((want & VIA_IM_T2) && s->t2_run && !(s->acr & 0x20)) {
			unsigned long t = s->t2_count + 1;
			if (!n || t < n) n = t;
		}
		if (s->sr_run && m != 0 && (m & 3) != 3) {
			// the shift register runs on its own: T2 low byte or phi2
			unsigned long t = ((m & 3) == 2) ? 1 : (s->t2_count & 0xff) + 1;
			if (!n || t < n) n = t;
		}
		if ((s->acr & 0x80) && s->t1_run) {
			// PB7 output toggles with T1
			unsigned long t = s->t1_count + 1;
			if (!n || t < n) n = t;
		}
	}
	if (n) {
		set_alarm_clock(&via->alarm, via->next_cycle + n);
	} else {
		clr_alarm_clock(&via->alarm);
	}
}

static void catch_up_to(VIA *via, CLOCK clk) {
	if (via->next_cycle >= clk) return;
	get_inputs(via);
	while (via->next_cycle < clk) {
		step(via, &no_access, via->next_cycle);
		via->next_cycle++;
	}
}

void via_catch_up(VIA *via) {
	if (via->busy) return;
	catch_up_to(via, via->bus->actx.clk);
	schedule(via);
}

static void alarm_cb(alarm_t *alarm, CLOCK current) {
	VIA *via = (VIA *) alarm->datap;
	(void) current;
	catch_up_to(via, alarm->clk);
	schedule(via);
}

static uchar access(VIA *via, const access_t *a) {
	CLOCK clk = via->bus->actx.clk;
	uchar v;
	catch_up_to(via, clk);
	get_inputs(via);
	v = step(via, a, via->next_cycle);
	via->next_cycle++;
	schedule(via);
	return v;
}

// read/write to VIA registers by the CPU
void via_wr(VIA *via, scnt addr, uchar val) {
	access_t a;
	a.ren = 0;
	a.wen = 1;
	a.addr = addr & 0x0f;
	a.data = val;
	access(via, &a);
}

uchar via_rd(VIA *via, scnt addr) {
	access_t a;
	a.ren = 1;
	a.wen = 0;
	a.addr = addr & 0x0f;
	a.data = 0;
	return access(via, &a);
}

// extern trigger to set CA1 / CA2 / CB1 / CB2 input state
static void set_input(VIA *via, uchar *pin, uchar flag) {
	flag = !!flag;
	if (*pin == flag) return;
	if (!via->busy) catch_up_to(via, via->bus->actx.clk);
	*pin = flag;
	if (!via->busy) schedule(via);
}

void via_ca1(VIA *via, uchar flag) { set_input(via, &via->ca1_in, flag); }
void via_ca2(VIA *via, uchar flag) { set_input(via, &via->ca2_in, flag); }
void via_cb1(VIA *via, uchar flag) { set_input(via, &via->cb1_in, flag); }
void via_cb2(VIA *via, uchar flag) { set_input(via, &via->cb2_in, flag); }

void via_inputs_changed(VIA *via) {
	if (via->busy) return;
	catch_up_to(via, via->bus->actx.clk);
	get_inputs(via);
	schedule(via);
}

void via_init(VIA *via, BUS *bus, const char *name) {
	via_state_t *s;

	memset(via, 0, sizeof(VIA));

	via->bus = bus;
	via->name = name;

	via->pa_in = via->pb_in = 0xff;
	via->ca1_in = via->ca2_in = via->cb1_in = via->cb2_in = 1;

	s = &via->s;
	s->timer_a_latch = LATCH_RESET;
	s->timer_b_latch = LATCH_RESET & 0xff;
	s->t1_count = s->t1_count_prev = LATCH_RESET;
	s->t2_count = s->t2_count_next = s->t2_count_prev = LATCH_RESET;
	s->last_data = 0x55;
	s->ca1_d1 = s->ca1_d2 = s->ca2_d1 = s->ca2_d2 = 1;
	s->cb1_d1 = s->cb1_d2 = s->cb2_d1 = s->cb2_d2 = 1;
	s->ca2_handshake_o = s->ca2_pulse_o = 1;
	s->cb2_handshake_o = s->cb2_pulse_o = 1;
	s->t1_pb7_reg = s->t1_pb7_prev = 1;
	s->t2_pb6_sampled = s->t2_pb6_reg = 1;
	s->sclk_latch = s->sclo_cb1 = 1;
	s->sr_cnt_latch = s->sr_cnt = 0x1f;
	s->cb1_l2 = s->cb1_l3 = 1;

	via->out_pa = s->pra;
	via->out_ddra = s->ddra;
	via->out_pb = pb_out(s);
	via->out_ddrb = ddrb_eff(s);
	via->out_ca2 = via->out_cb1 = via->out_cb2 = 1;

	via->next_cycle = bus->actx.clk;

	alarm_init(&via->alarm, "VIA", &bus->actx, alarm_cb, 0, via);
}

