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
static void set_irq(scnt mask, uchar value) { irq = value; }
static CLOCK edge_time;
static int edges;
static void cb1(uchar level, CLOCK clock) { edge_time = clock; edges++; }

static void init(VIA *v, BUS *bus)
{
	alarm_context_init(&bus->actx, "test");
	via_init(v, bus, "test");
	v->set_interrupt = set_irq;
	v->set_cb1_out = cb1;
	irq = edges = 0;
}

static void output_mode(int mode, int half_period)
{
	VIA v;
	BUS bus;
	int i;
	init(&v, &bus);
	via_wr(&v, VIA_T2LL, 3);
	via_wr(&v, VIA_ACR, mode << 2);
	via_wr(&v, VIA_IER, 0x80 | VIA_IM_SR);
	via_wr(&v, VIA_SR, 0xa5);
	if (mode == 6) advance_clock(&bus.actx, 1);
	for (i = 0; i < 8; i++) {
		advance_clock(&bus.actx, half_period);
		assert(v.sr_cb2 == ((0xa5 >> (7 - i)) & 1));
		assert(edge_time == (CLOCK)(2 * i + 1) * half_period + (mode == 6));
		advance_clock(&bus.actx, half_period);
	}
	assert(edges == 16);
	assert(v.sr == 0xa5);
	if (mode == 4) {
		assert(!irq && v.sr_active);
		advance_clock(&bus.actx, 16 * half_period);
		assert(edges == 32);
	} else {
		assert(irq && !v.sr_active);
		assert(via_rd(&v, VIA_IFR) & VIA_IM_SR);
		via_wr(&v, VIA_IFR, VIA_IM_SR);
		assert(!irq);
		advance_clock(&bus.actx, 16 * half_period);
		assert(edges == 16);
	}
	via_wr(&v, VIA_ACR, 0);
	assert(v.sralarm.clk == CLOCK_MAX);
}

static void input_mode(int mode, int half_period)
{
	VIA v;
	BUS bus;
	int i;
	init(&v, &bus);
	via_wr(&v, VIA_T2LL, 3);
	via_wr(&v, VIA_ACR, mode << 2);
	via_wr(&v, VIA_SR, 0);
	if (mode == 2) advance_clock(&bus.actx, 1);
	for (i = 0; i < 8; i++) {
		via_cb2(&v, (0x96 >> (7 - i)) & 1);
		advance_clock(&bus.actx, 2 * half_period);
	}
	assert(v.sr == 0x96);
	assert(v.ifr & VIA_IM_SR);
	assert(via_rd(&v, VIA_SR) == 0x96);
	assert(!(v.ifr & VIA_IM_SR));
}

static void external_mode(void)
{
	VIA v;
	BUS bus;
	int i;
	init(&v, &bus);
	via_wr(&v, VIA_ACR, 3 << 2);
	via_wr(&v, VIA_SR, 0);
	advance_clock(&bus.actx, 100);
	assert(v.sr == 0 && !(v.ifr & VIA_IM_SR));
	for (i = 0; i < 8; i++) {
		via_cb2(&v, (0x59 >> (7 - i)) & 1);
		via_cb1(&v, 0);
		via_cb1(&v, 1);
	}
	assert(v.sr == 0x59 && (v.ifr & VIA_IM_SR));
	via_wr(&v, VIA_ACR, 7 << 2);
	via_wr(&v, VIA_SR, 0xc3);
	for (i = 0; i < 8; i++) {
		via_cb1(&v, 0);
		assert(v.sr_cb2 == ((0xc3 >> (7 - i)) & 1));
		via_cb1(&v, 1);
	}
	assert(v.ifr & VIA_IM_SR);
}

static void control_and_interrupts(void)
{
	VIA v;
	BUS bus;
	init(&v, &bus);
	via_wr(&v, VIA_PCR, 0xc0);
	assert(v.sr_cb2 == 0);
	via_wr(&v, VIA_PCR, 0xe0);
	assert(v.sr_cb2 == 1);
	via_wr(&v, VIA_T2LL, 0);
	via_wr(&v, VIA_ACR, 4 << 2);
	assert(v.sr_active);
	via_wr(&v, VIA_SR, 0x55);
	advance_clock(&bus.actx, 2);
	via_rd(&v, VIA_SR);
	assert(v.sr_count == 1);
	via_wr(&v, VIA_ACR, 0);
	assert(!v.sr_active && v.sr_cb1 == 1 && v.sr_cb2 == 1);

	via_wr(&v, VIA_ACR, 7 << 2);
	via_wr(&v, VIA_SR, 0x55);
	for (int i = 0; i < 8; i++) {
		via_cb1(&v, 0);
		via_cb1(&v, 1);
	}
	assert(!irq && (v.ifr & VIA_IM_SR));
	via_wr(&v, VIA_IER, 0x80 | VIA_IM_SR);
	assert(irq && (via_rd(&v, VIA_IFR) & VIA_IM_IRQ));
	via_wr(&v, VIA_IER, VIA_IM_SR);
	assert(!irq && (v.ifr & VIA_IM_SR));
	via_wr(&v, VIA_IFR, VIA_IM_SR);
	assert(!(v.ifr & VIA_IM_SR));
}

int main(void)
{
	output_mode(4, 5);
	output_mode(5, 5);
	output_mode(6, 1);
	input_mode(1, 5);
	input_mode(2, 1);
	external_mode();
	control_and_interrupts();
	puts("VIA shift register tests passed");
	return 0;
}
