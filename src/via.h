
/* MOS 6522 registers */
#define VIA_PRB         0  /* Port B */
#define VIA_PRA         1  /* Port A */
#define VIA_DDRB        2  /* Data direction register for port B */
#define VIA_DDRA        3  /* Data direction register for port A */

#define VIA_T1CL        4  /* Timer 1 count low */
#define VIA_T1CH        5  /* Timer 1 count high */
#define VIA_T1LL        6  /* Timer 1 latch low */
#define VIA_T1LH        7  /* Timer 1 latch high */
#define VIA_T2CL        8  /* Timer 2 count low - read only */
#define VIA_T2LL        8  /* Timer 2 latch low - write only */
#define VIA_T2CH        9  /* Timer 2 count high - read only */
#define VIA_T2LH        9  /* Timer 2 latch high - write only */

#define VIA_SR          10 /* Serial port shift register */
#define VIA_ACR         11 /* Auxiliary control register */
#define VIA_PCR         12 /* Peripheral control register */

#define VIA_IFR         13 /* Interrupt flag register */
#define VIA_IER         14 /* Interrupt control register */
#define VIA_PRA_NHS     15 /* Port A with no handshake */

/* Interrupt Masks  */
/* MOS 6522 */
#define VIA_IM_IRQ      128     /* Control Bit */
#define VIA_IM_T1       64      /* Timer 1 underflow */
#define VIA_IM_T2       32      /* Timer 2 underflow */
#define VIA_IM_CB1      16      /* Handshake */
#define VIA_IM_CB2      8       /* Handshake */
#define VIA_IM_SR       4       /* Shift Register completion */
#define VIA_IM_CA1      2       /* Handshake */
#define VIA_IM_CA2      1       /* Handshake */


/*
 * Internal state of the VIA, one field per register (flip-flop) of the
 * VHDL model in cbmio/petio/via6522*.vhd (after Gideon Zweijtzer's VIA).
 * The model is clocked with both edges of phi2, once per bus cycle.
 */
typedef struct {
	// registers written by the CPU
	uchar pra, ddra, prb, ddrb;
	uchar acr, pcr;
	uchar irq_mask, irq_flags, irq_clr_strobe;
	uchar last_data;
	unsigned int timer_a_latch;	// 16 bit
	uchar timer_b_latch;		// low byte only

	// input synchronisers and edge detection
	uchar ca1_d1, ca1_d2, ca2_d1, ca2_d2, cb1_d1, cb1_d2, cb2_d1, cb2_d2;
	uchar ira, irb;			// input latches

	// handshake outputs
	uchar ca2_handshake_o, ca2_pulse_o, cb2_handshake_o, cb2_pulse_o;

	// timer A (T1)
	unsigned int t1_count, t1_count_prev;
	uchar t1_ufl, t1_ufl_prev, w_t1c_h, t1_run, s_t1, t1_pb7_reg, t1_pb7_prev;

	// timer B (T2)
	unsigned int t2_count, t2_count_next, t2_count_prev;
	uchar w_t2c_h, t2_pb6_sampled, t2_pb6_reg, t2_pb6_fall;
	uchar t2l_ufl_prev, t2l_ufl_reg, t2h_ufl, t2_cin, t2_run, s_t2;

	// shift register
	uchar sr_run, cb1_l2, cb1_l3, sr_latch_pre, sr_latch_write, sr_latch;
	uchar ser_cb2_o, sr_shift, sr, sclk_toggle, sclk_latch, sclo_cb1;
	uchar sr_cnt_latch, sr_cnt, sr_done;
} via_state_t;

typedef struct {
	BUS *bus;

	const char *name;

	// instance-specific functions that need to be set per instance
	//
	// get_port_?_in return the level of the external signals at the port
	// pins (unconnected input pins as high, i.e. pulled up); bits where the
	// VIA drives the pin are taken from the VIA itself. They are called when
	// the VIA catches up with the current time, so they must not change
	// between calls unless the change is announced with via_inputs_changed().
	//
	// set_* functions are called when an output changes
	//
	uchar (*get_port_a_in)(uchar origdata);
	void (*set_port_a_out)(uchar data, uchar dir);
	void (*set_ca2_out)(uchar flag);

	uchar (*get_port_b_in)(uchar origdata);
	void (*set_port_b_out)(uchar data, uchar dir);
	void (*set_cb1_out)(uchar flag, CLOCK clock);
	void (*set_cb2_out)(uchar flag, CLOCK clock);

	// external input pins (pulled up when not driven)
	uchar pa_in, pb_in;
	uchar ca1_in, ca2_in, cb1_in, cb2_in;

	// internal state
	via_state_t s;

	// last values given to the output callbacks
	uchar out_pa, out_ddra, out_pb, out_ddrb;
	uchar out_ca2, out_cb1, out_cb2;
	uchar irq_out;

	// first bus cycle that has not been simulated yet
	CLOCK next_cycle;
	// in a callback, no catch-up (the VIA is in the middle of a cycle)
	int busy;

	alarm_t alarm;

	void (*set_interrupt)(scnt int_num, uchar flag);
	scnt int_num;
} VIA;

// initialize a VIA
// sets all(!) fields. read/write_port_* must be set afterwards
void via_init(VIA *, BUS *, const char *name);

// read/write to VIA registers by the CPU
void via_wr(VIA *via, scnt addr, uchar val);
uchar via_rd(VIA *via, scnt addr);

// extern trigger to set CA1 / CA2 / CB1 / CB2 input state
void via_ca1(VIA *via, uchar flag);
void via_ca2(VIA *via, uchar flag);

void via_cb1(VIA *via, uchar flag);
void via_cb2(VIA *via, uchar flag);

// the external port inputs (get_port_?_in) have changed
void via_inputs_changed(VIA *via);

// bring the VIA up to the current time (e.g. before looking at its state)
void via_catch_up(VIA *via);

// current output levels (as driven by the VIA; 1 when not driven)
uchar via_pa_out(VIA *via);
uchar via_pb_out(VIA *via);
// CA2/CB1/CB2: returns -1 when the pin is an input, else the level
int via_ca2_out(VIA *via);
int via_cb1_out(VIA *via);
// CB1 as seen by another chip during phi2 of the current cycle (after via_catch_up)
int via_cb1_out_phi2(VIA *via);
int via_cb2_out(VIA *via);

