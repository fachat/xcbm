
/*
 * I2C interface at $e80c-$e80f, see fpga/I2C.md
 *
 * The switch connects the I2C master to these busses:
 *   0 keyboard / internal
 *   1 UEXT
 *   2 CS/A bus
 *   3 HDMI (DDC)
 * Only the HDMI bus has a device, the monitor.
 */

#include <stdio.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"

#include "pca9665.h"
#include "i2cdev.h"
#include "i2c.h"

#define	I2C_INT_MASK	0x40

#define	SWITCH_ADDR	0x70
#define	BUS_HDMI	3

static int configured;
static int fitted;
static int hpd;

static pca9665_t pca;
static i2cswitch_t i2csw;
static hdmimon_t monitor;

static alarm_t alarm;
static alarm_context_t *actx;

static void i2c_irq(void *opaque, int active) {
	static int irq_state;

	(void) opaque;
	if (active != irq_state) {
		irq_state = active;
		cpu_set_irq(I2C_INT_MASK, active);
	}
}

static void update_alarm(void) {
	if (alarm.clk != pca.due) {
		set_alarm_clock(&alarm, pca.due);
	}
}

static void i2c_alarm(alarm_t *a, CLOCK now) {
	(void) a;
	pca9665_service(&pca, now);
	set_alarm_clock(&alarm, pca.due);
}

void i2c_configure(int is_fitted, int has_switch, int has_monitor) {
	configured = 1;
	fitted = is_fitted;
	hpd = is_fitted && has_monitor;
	i2cswitch_init(&i2csw, has_switch ? SWITCH_ADDR : 0);
	if (has_monitor) {
		hdmimon_init(&monitor);
		i2cswitch_attach(&i2csw, BUS_HDMI, &monitor.dev);
	}
}

void i2c_init(BUS *bus) {
	// default, when there is no -H option
	if (!configured) i2c_configure(1, 1, 1);

	if (!fitted) return;

	actx = &bus->actx;
	alarm_init(&alarm, "I2C", actx, i2c_alarm, 0, NULL);
	pca9665_init(&pca, &i2csw.master, i2c_irq, NULL);
}

int i2c_is_fitted(void) {
	return fitted;
}

void i2c_wr(scnt addr, scnt val) {
	logout(0, "i2c_wr %02x to %d", val, addr & 3);
	pca9665_write(&pca, addr & 3, val, actx->clk);
	update_alarm();
}

scnt i2c_rd(scnt addr) {
	scnt val = pca9665_read(&pca, addr & 3, actx->clk);
	update_alarm();
	return val;
}

scnt i2c_peek(scnt addr) {
	return pca9665_peek(&pca, addr & 3);
}

int i2c_hpd(void) {
	return hpd;
}

void i2c_reset_switch(void) {
	i2cswitch_reset(&i2csw);
}

