
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "via.h"
#include "cpu.h"


static void t1alarm_cb(alarm_t *, CLOCK);

/* timer values do not depend on a certain value here, but PB7 does... */
#define TAUOFFSET       (-1)

// copied from VICE viacore.c

inline static void update_int(VIA *via_context, CLOCK rclk)
{
	if (via_context->set_interrupt)
		via_context->set_interrupt(via_context->int_num,
			(via_context->ifr & via_context->ier & 0x7f) != 0);
}

static int sr_mode(VIA *via) { return (via->acr >> 2) & 7; }
static int sr_timer_mode(int mode) { return mode == 1 || mode == 4 || mode == 5; }
static int sr_internal_mode(int mode) { return sr_timer_mode(mode) || mode == 2 || mode == 6; }

static void sr_cb1_out(VIA *via, uchar level, CLOCK clock)
{
	if (via->sr_cb1 != level) {
		via->sr_cb1 = level;
		if (via->set_cb1_out) via->set_cb1_out(level, clock);
	}
}

static void sr_cb2_out(VIA *via, uchar level, CLOCK clock)
{
	if (via->sr_cb2 != level) {
		via->sr_cb2 = level;
		if (via->set_cb2_out) via->set_cb2_out(level, clock);
	}
}

static void sr_edge(VIA *via, uchar level, CLOCK clock)
{
	int mode = sr_mode(via);
	if (!via->sr_active) return;
	if (mode >= 4 && !level) {
		uchar bit = via->sr >> 7;
		sr_cb2_out(via, bit, clock);
		via->sr = (via->sr << 1) | bit;
		via->sr_count++;
	} else if (mode > 0 && mode < 4 && level) {
		via->sr = (via->sr << 1) | via->last_cb2;
		via->sr_count++;
	}
	if (via->sr_count == 8 && (mode < 4 || mode == 7 || level)) {
		via->sr_count = 0;
		if (mode != 4) {
			via->sr_active = 0;
			via->ifr |= VIA_IM_SR;
			update_int(via, clock);
		}
	}
}

static void sr_alarm_cb(alarm_t *alarm, CLOCK current)
{
	VIA *via = alarm->datap;
	CLOCK clock = alarm->clk;
	int mode = sr_mode(via);
	uchar level = !via->sr_cb1;
	sr_cb1_out(via, level, clock);
	sr_edge(via, level, clock);
	if (via->sr_active && sr_internal_mode(mode))
		set_alarm_clock(alarm, clock + (sr_timer_mode(mode) ? via->t2ll + 2 : 1));
	else
		clr_alarm_clock(alarm);
}

static void sr_start(VIA *via, CLOCK clock, int writing)
{
	int mode = sr_mode(via);
	int running = via->sr_active;
	via->ifr &= ~VIA_IM_SR;
	update_int(via, clock);
	if (running && !writing && mode != 3 && mode != 7) return;
	via->sr_count = 0;
	via->sr_active = mode != 0;
	if (running && via->sralarm.clk != CLOCK_MAX) return;
	clr_alarm_clock(&via->sralarm);
	if (sr_internal_mode(mode)) {
		sr_cb1_out(via, 1, clock);
		set_alarm_clock(&via->sralarm, clock + (sr_timer_mode(mode) ? via->t2ll + 2 : 2));
	}
}
#define	FULL_CYCLE_2	2
/*
 * Get the current Timer 1 value.
 *
 * The datasheet claims:
 * Only in continuous mode, T1 reloads from the latch after it shows underflow (FFFF).
 * A full cycle of T1 therefore takes (tal + 2) cycles: N, N-1, ..., 1, , 0, FFFF.
 * FULL_CYCLE_2 is the name of this 2, to make it clear where it occurs.
 *      
 * In practice it seems that this happens also in one-shot mode.
 *       
 * tau is used to indicate when T1 gets/was reloaded from the latch.
 */
inline static CLOCK viata(VIA *via_context, CLOCK rclk)
{
	// VICE viacore_t1()

    if (rclk < via_context->tau - TAUOFFSET) {
        return via_context->tau - TAUOFFSET - rclk - FULL_CYCLE_2;
    } else {
	unsigned int full_cycle = via_context->tal + FULL_CYCLE_2;
	CLOCK time_past_last_reload = rclk - via_context->tau;
	unsigned int partial_cycle = time_past_last_reload % full_cycle;

        return (via_context->tal - partial_cycle);
    }
}

inline static CLOCK viatb(VIA *via_context, CLOCK rclk)
{
    CLOCK t2;

    if (via_context->acr & 0x20) {
        t2 = (via_context->t2ch << 8) | via_context->t2cl;
    } else {
        t2 = via_context->tbu - rclk - 2;

        if (via_context->tbi) {
            uint8_t t2hi = via_context->t2ch;

            if (rclk == via_context->tbi + 1) {
                t2hi--;
            }

            t2 = (t2hi << 8) | (t2 & 0xff);
        }
    }

    return t2;
}

inline static void update_viatal(VIA *via_context, CLOCK rclk)
{
	// VICE update_via_t1_latch()

    if (rclk >= via_context->tau) {
	unsigned int full_cycle = via_context->tal + FULL_CYCLE_2;
	CLOCK time_past_last_reload = rclk - via_context->tau;
	/*
	 * Calculate the number of full T1 cycles, rounded way up
	 * to get tau ahead of rclk, but at most by 1 full_cycle
	 */

        CLOCK nuf = 1 + (time_past_last_reload / full_cycle);
	via_context->tau += nuf * full_cycle;
    }

    via_context->tal = via_context->t1ll
                       + (via_context->t1lh << 8);
}

/*
 * This alarm takes care of generating the T1 IRQ: VIA_IM_T1.
 * It also toggles PB7.
 * It runs after the T1 reads 0000.
 */
static void t1alarm_cb(alarm_t *alarm, CLOCK rclk)
{
	VIA *via_context = (VIA *)alarm->datap;

logout(0, "t1alarm_cb");

	if (!(via_context->acr & 0x40)) {     /* one-shot mode */
		clr_alarm_clock(alarm);
		via_context->tai = 0;
	} else {                    /* continuous mode */
		unsigned int full_cycle = via_context->tal + FULL_CYCLE_2;
		/* load counter with latch value */
		via_context->tai += full_cycle;
		set_alarm_clock(alarm, via_context->tai);

		/* Let tau also keep up with the cpu clock
	  	   this should avoid "% (via_context->tal + 2)" case */
		via_context->tau += full_cycle;
	}

	via_context->ifr |= VIA_IM_T1;
	update_int(via_context, rclk + 1);

	via_context->t1pb7 ^= 0x80;
}


// read/write to VIA registers by the CPU
void via_wr(VIA *via, scnt addr, uchar val) {

	CLOCK rclk = via->bus->actx.clk;

	uchar reg = addr & 0x0f;

	//logout(0, "% 6d - %04x: %s write %02x to reg %02x", rclk, cpu_pc(via->bus->cpu), via->name, val, reg);

	switch(reg) {
	case VIA_PRB:
		via->data_b = val;
		if (via->set_port_b_out) {
			via->set_port_b_out(via->data_b, via->ddir_b);
		}
		break;
	case VIA_PRA:
	case VIA_PRA_NHS:	// TODO: handshake
		via->data_a = val;
		if (via->set_port_a_out) {
			via->set_port_a_out(via->data_a, via->ddir_a);
		}
		break;
	case VIA_DDRB:
		via->ddir_b = val;
		break;
	case VIA_DDRA:
		via->ddir_a = val;
		break;
		// TODO timer stuff
	case VIA_T1CL:
	case VIA_T1LL:
		via->t1ll = val;
		update_viatal(via, rclk);
		break;
	case VIA_T1CH:
		via->t1lh = val;
		update_viatal(via, rclk);
		// load counter with latch value
		via->tau = rclk + via->tal + 3 + TAUOFFSET;
		via->tai = rclk + via->tal + 1 + TAUOFFSET;
		// set alarm at via->tai
	logout(1, "set T1 alarm to %d", via->tai);
		set_alarm_clock(&via->t1alarm, via->tai);
		// set PB7 state
		via->t1pb7 = 0;
		// clear T1 interrupt
		via->ifr &= ~VIA_IM_T1;
		update_int(via, rclk);
		break;
	case VIA_T1LH:
		via->t1lh = val;
		update_viatal(via, rclk);
		// update interrupt flag (Note Synertek datasheet seems wrong here)
		via->ifr &= ~VIA_IM_T1;
		update_int(via, rclk);
		break;
	case VIA_T2LL:	// T2CL is read only
		via->t2ll = val;
		break;
	case VIA_T2LH:	// T2CH is read only
		via->t2lh = val;
		via->t2cl = via->t2ll;
		via->t2ch = via->t2lh;

		/* start T2 only in timer mode, leave unchanged in pulse counting mode */
		if (!(via->acr & 0x20)) {
			/* set the next alarm to the low latch value as timer cascading mode change 
			matters at each underflow of the T2 low counter */
			via->tbu = rclk + via->t2cl + 3;
			via->tbi = rclk + via->t2cl + 1;
			//alarm_set(via_context->t2_alarm, via_context->tbi);
		}
		if (via->sr_active && sr_timer_mode(sr_mode(via)))
			set_alarm_clock(&via->sralarm, rclk + via->t2ll + 2);

		/* Clear T2 interrupt */
		via->ifr &= ~VIA_IM_T2;
		update_int(via, rclk);
		break;
	case VIA_SR:
		via->sr = val;
		sr_start(via, rclk, 1);
		break;
	case VIA_ACR: 
		if ((via->acr ^ val) & 0x1c) {
			int was_active = via->sr_active;
			int mode = (val >> 2) & 7;
			clr_alarm_clock(&via->sralarm);
			via->sr_active = mode && (was_active || mode == 4);
			if (via->sr_count == 8 && mode > 0 && mode < 4)
				via->sr_count = 0;
			via->acr = val;
			if (via->sr_active && sr_internal_mode(mode)) {
				sr_cb1_out(via, 1, rclk);
				set_alarm_clock(&via->sralarm, rclk + (sr_timer_mode(mode) ? via->t2ll + 2 : 2));
			} else if (mode == 0) {
				via->sr_count = 0;
			}
		}
		via->acr = val;
		if (!(val & 0x1c)) {
			sr_cb1_out(via, 1, rclk);
			sr_cb2_out(via, (via->pcr & 0xc0) == 0xc0 ?
				(via->pcr >> 5) & 1 : 1, rclk);
		} else if ((val & 0x1c) < 0x10) {
			sr_cb2_out(via, 1, rclk);
		}
		break;
	case VIA_PCR:
		via->pcr = val;
		if (!(via->acr & 0x1c) && (val & 0xc0) == 0xc0)
			sr_cb2_out(via, (val >> 5) & 1, rclk);
		break;
	case VIA_IFR:
		via->ifr &= ~(val & 0x7f);
		update_int(via, rclk);
		break;
	case VIA_IER:
		if (val & VIA_IM_IRQ) {
			/* set interrupts */
			via->ier |= val & 0x7f;
		} else {
			/* clear interrupts */
			via->ier &= ~val;
		}
		update_int(via, rclk);
		break;	
	}
}

uchar via_rd(VIA *via, scnt addr) {

	register uchar rv = 0xff;	// default if get function not set

	uchar reg = addr & 0x0f;
	
	CLOCK rclk = via->bus->actx.clk;


	switch(reg) {
	case VIA_PRB:
		if (via->get_port_b_in) {
			rv = via->get_port_b_in(via->data_b);
		}
		rv = (via->ddir_b & via->data_b) | ((via->ddir_b ^ 0xff) & rv);
		break;
	case VIA_PRA:
	case VIA_PRA_NHS:	// TODO no handshake
		if (via->get_port_a_in) {
			rv = via->get_port_a_in(via->data_a);
		}
		rv = (via->ddir_a & via->data_a) | ((via->ddir_a ^ 0xff) & rv);
		break;
	case VIA_DDRB:
		rv = via->ddir_b;	
		break;
	case VIA_DDRA:
		rv = via->ddir_a;
		break;
	case VIA_T1CL:
		via->ifr &= ~VIA_IM_T1;
		update_int(via, rclk);
		rv = (uchar) (viata(via, rclk) & 0xff);
		break;
	case VIA_T1CH:
		rv = (uchar) ((viata(via, rclk) >> 8) & 0xff);
		break;
	case VIA_T1LL: 
		rv = via->t1ll;
		break;
	case VIA_T1LH:
		rv = via->t1lh;
		break;
	case VIA_T2CL:
		via->ifr &= ~VIA_IM_T2;
		update_int(via, rclk);
		rv = (uchar) (viatb(via, rclk) & 0xff);
		break;
	case VIA_T2CH:
		rv = (uchar) ((viatb(via, rclk) >> 8) & 0xff);
		break;
	case VIA_SR:
		rv = via->sr;
		sr_start(via, rclk, 0);
		break;
	case VIA_ACR:
		rv = via->acr;
		break;
	case VIA_PCR:
		rv = via->pcr;
		break;
	case VIA_IFR:
		rv = via->ifr;
		if (via->ifr & via->ier) {
			rv |= 0x80;
		}
		break;
	case VIA_IER:
		rv = via->ier | 0x80;
		break;
	}

	//logout(0, "%04x: %s read from reg %02x as %02x", cpu_pc(via->bus->cpu), via->name, reg, rv);
	return rv;
}

// extern trigger to set CA1 / CA2 input state
void via_ca1(VIA *via, uchar flag);

void via_ca2(VIA *via, uchar flag);

void via_cb1(VIA *via, uchar flag) {
	uchar level = !!flag;
	int mode = sr_mode(via);
	if (level != via->last_cb1 && (mode == 3 || mode == 7))
		sr_edge(via, level, via->bus->actx.clk);
	via->last_cb1 = level;
}

void via_cb2(VIA *via, uchar flag) {
	via->last_cb2 = !!flag;
}


void via_init(VIA *via, BUS *bus, const char *name) {

	memset(via, 0, sizeof(VIA));

	via->bus = bus;
	via->name = name;

	via->tal = 0xffff;
	via->t2cl = 0xff;
	via->t2ch = 0xff;
	via->t2ll = 0xff;
	via->last_cb1 = via->last_cb2 = 1;
	via->sr_cb1 = via->sr_cb2 = 1;

	alarm_init(&via->t1alarm, "VIA T1", &bus->actx, t1alarm_cb, 0, via);
	alarm_init(&via->t2alarm, "VIA T2", &bus->actx, NULL, 0, via);
	alarm_init(&via->sralarm, "VIA SR", &bus->actx, sr_alarm_cb, 0, via);

	update_int(via, bus->actx.clk);
}

