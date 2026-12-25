
/*
 * TCA9548A I2C switch, with the devices on the busses behind it
 *
 * Follows fpga/vhdl/tca9548a.vhd: control bit n connects bus n, any combination
 * is allowed. A new value takes effect with the STOP condition. When more than
 * one device answers, the master sees the wired-AND.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "i2cdev.h"

static int is_connected(const i2cswitch_t *sw, int bus) {
	return !sw->has_switch || (sw->sw_active & (1 << bus));
}

static int sw_address(void *opaque, unsigned char addr_rw) {
	i2cswitch_t *sw = opaque;
	int ack = 0;

	sw->sw_selected = sw->has_switch && (addr_rw >> 1) == sw->sw_addr;
	if (sw->sw_selected) {
		ack = 1;
	}
	for (int i = 0; i < sw->num_devs; i++) {
		i2cdev_t *dev = sw->devs[i];
		sw->selected[i] = is_connected(sw, sw->bus[i])
				&& (addr_rw >> 1) == dev->addr
				&& dev->start(dev, addr_rw & 1);
		ack |= sw->selected[i];
	}
	return ack;
}

static int sw_write(void *opaque, unsigned char val) {
	i2cswitch_t *sw = opaque;
	int ack = 0;

	if (sw->sw_selected) {
		sw->sw_ctrl = val;
		ack = 1;
	}
	for (int i = 0; i < sw->num_devs; i++) {
		if (sw->selected[i]) {
			// a device that does not send ACK ignores the following bytes
			sw->selected[i] = sw->devs[i]->write(sw->devs[i], val);
			ack |= sw->selected[i];
		}
	}
	return ack;
}

static unsigned char sw_read(void *opaque, int ack) {
	i2cswitch_t *sw = opaque;
	unsigned char val = 0xff;

	if (sw->sw_selected) {
		val &= sw->sw_ctrl;
		sw->sw_selected = ack;
	}
	for (int i = 0; i < sw->num_devs; i++) {
		if (sw->selected[i]) {
			val &= sw->devs[i]->read(sw->devs[i]);
			sw->selected[i] = ack;
		}
	}
	return val;
}

static void sw_stop(void *opaque) {
	i2cswitch_t *sw = opaque;

	sw->sw_active = sw->sw_ctrl;
	sw->sw_selected = 0;
	memset(sw->selected, 0, sizeof(sw->selected));
}

void i2cswitch_reset(i2cswitch_t *sw) {
	sw->sw_ctrl = 0;
	sw->sw_active = 0;
	sw->sw_selected = 0;
	if (sw->has_switch) {
		// devices are disconnected
		memset(sw->selected, 0, sizeof(sw->selected));
	}
}

void i2cswitch_init(i2cswitch_t *sw, unsigned char sw_addr) {
	memset(sw, 0, sizeof(*sw));
	sw->has_switch = sw_addr != 0;
	sw->sw_addr = sw_addr;
	sw->master.address = sw_address;
	sw->master.write = sw_write;
	sw->master.read = sw_read;
	sw->master.stop = sw_stop;
	sw->master.opaque = sw;
}

void i2cswitch_attach(i2cswitch_t *sw, int bus, i2cdev_t *dev) {
	if (sw->num_devs >= I2C_MAX_DEVS || bus < 0 || bus >= I2C_NUM_BUS) {
		fprintf(stderr, "Cannot attach I2C device %s to bus %d\n", dev->name, bus);
		exit(1);
	}
	sw->devs[sw->num_devs] = dev;
	sw->bus[sw->num_devs] = bus;
	sw->num_devs++;
}

