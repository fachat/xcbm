/*
 * USB hub, used when there is more than one device
 */

#include <string.h>

#include "log.h"
#include "usbdev.h"

/* features, and at the same time bit numbers of the port status (0-15) and
   the port change bits (16-31) */
#define	CONNECTION	0
#define	ENABLE		1
#define	RESET		4
#define	POWER		8
#define	LOW_SPEED	9
#define	C_CONNECTION	16
#define	C_ENABLE	17
#define	C_RESET		20

#define	BIT(x)		(1ul << (x))

#define	T_RESET		10000	/* us */

typedef struct {
	usbdev_t *dev;		/* NULL if unused */
	unsigned long status;
	uint64_t reset_end;
} port_t;

static struct {
	int num;
	port_t port[USBHUB_MAXPORTS];
} hub;

static usbdev_t hubdev;

static const uint8_t device_desc[18] = {
	18, 1, 0x10, 0x01, 9, 0, 0, 8,
	0x09, 0x12, 0x03, 0x00, 0x00, 0x01, 1, 2, 0, 1
};
static const uint8_t config_desc[] = {
	9, 2, 25, 0, 1, 1, 0, 0xe0, 50,
	9, 4, 0, 0, 1, 9, 0, 0, 0,
	7, 5, 0x81, 3, 1, 0, 12
};
static const char *const strings[] = { "xupet", "USB Hub", NULL };
static const usb_desc_t descs = { device_desc, config_desc, strings };

/* update a port, for (dis)connects and the end of a reset */
static void update_port(port_t *p) {
	int connected = p->dev && !p->dev->gone && (p->status & BIT(POWER));

	if (connected != ((p->status & BIT(CONNECTION)) != 0)) {
		p->status &= ~(BIT(CONNECTION) | BIT(ENABLE) | BIT(RESET) | BIT(LOW_SPEED));
		if (connected) {
			p->status |= BIT(CONNECTION);
			if (p->dev->speed == USB_LOW) p->status |= BIT(LOW_SPEED);
		}
		if (p->dev) p->dev->ready = 0;
		p->status |= BIT(C_CONNECTION);
	}
	if ((p->status & BIT(RESET)) && usb_clock >= p->reset_end) {
		p->status &= ~BIT(RESET);
		p->status |= BIT(ENABLE) | BIT(C_RESET);
		usbdev_reset(p->dev);
	}
}

static void hub_reset(usbdev_t *dev) {
	int i;
	(void)dev;
	/* unpowered until SET_FEATURE(PORT_POWER) */
	for (i = 0; i < hub.num; i++) {
		hub.port[i].status = 0;
		if (hub.port[i].dev) hub.port[i].dev->ready = 0;
	}
}

static int port_feature(port_t *p, int set, int feature) {
	switch (feature) {
	case POWER:
		if (set) p->status |= BIT(POWER);
		else p->status = 0;
		return 0;
	case RESET:
		if (set && (p->status & BIT(CONNECTION))) {
			p->status &= ~BIT(ENABLE);
			p->status |= BIT(RESET);
			p->reset_end = usb_clock + T_RESET;
		}
		return 0;
	case ENABLE:
		/* a port can only be enabled with a reset */
		if (!set) p->status &= ~BIT(ENABLE);
		else return USB_STALL;
		return 0;
	}
	if (feature >= C_CONNECTION && feature <= C_RESET) {
		if (!set) p->status &= ~BIT(feature);
		return 0;
	}
	/* e.g. suspend, indicators */
	return 0;
}

static int hub_control(usbdev_t *dev, const uint8_t *setup, uint8_t *data) {
	int req = setup[SETUP_REQ];
	int index = setup_word(setup, SETUP_INDEX);
	port_t *p = NULL;

	switch (setup[SETUP_TYPE]) {
	case 0xa0:
		if (req == USB_REQ_GET_DESCRIPTOR) {
			/* the descriptor type in the value is not checked, as
			   usb65 does not set it to $29 */
			data[0] = 9;
			data[1] = 0x29;
			data[2] = hub.num;
			data[3] = 0x09;		/* individual power switches */
			data[4] = 0;
			data[5] = 10;		/* 20 ms from power on to power good */
			data[6] = 50;
			data[7] = 0;		/* all removable */
			data[8] = 0xff;
			return 9;
		}
		if (req == USB_REQ_GET_STATUS) {
			memset(data, 0, 4);
			return 4;
		}
		return USB_STALL;
	case 0x20:
		return (req == USB_REQ_SET_FEATURE || req == USB_REQ_CLEAR_FEATURE) ? 0 : USB_STALL;
	case 0xa3:
	case 0x23:
		index &= 0xff;
		if (index < 1 || index > hub.num) return USB_STALL;
		p = &hub.port[index - 1];
		update_port(p);
		if (setup[SETUP_TYPE] == 0xa3) {
			if (req != USB_REQ_GET_STATUS) return USB_STALL;
			data[0] = p->status;
			data[1] = p->status >> 8;
			data[2] = p->status >> 16;
			data[3] = p->status >> 24;
			return 4;
		}
		if (req != USB_REQ_SET_FEATURE && req != USB_REQ_CLEAR_FEATURE) return USB_STALL;
		return port_feature(p, req == USB_REQ_SET_FEATURE, setup_word(setup, SETUP_VALUE));
	}
	return usbdev_std_control(dev, &descs, setup, data);
}

/* status change endpoint: one bit per port, starting with bit 1 */
static int hub_in(usbdev_t *dev, int ep, uint8_t *data) {
	int i, changes = 0;
	(void)dev;
	if (ep != 1) return USB_STALL;
	for (i = 0; i < hub.num; i++) {
		update_port(&hub.port[i]);
		if (hub.port[i].status >> 16) changes |= 2 << i;
	}
	if (!changes) return USB_NAK;
	data[0] = changes;
	return 1;
}

static usbdev_t *hub_route(usbdev_t *dev, int address) {
	int i;
	(void)dev;
	for (i = 0; i < hub.num; i++) {
		port_t *p = &hub.port[i];
		update_port(p);
		if ((p->status & BIT(ENABLE)) && p->dev->ready && p->dev->address == address)
			return p->dev;
	}
	return NULL;
}

static const usbdev_ops_t ops = {
	.reset = hub_reset, .control = hub_control, .in = hub_in, .route = hub_route
};

usbdev_t *usbhub_new(usbdev_t **devs, int num) {
	int i;
	hub.num = num > 4 ? USBHUB_MAXPORTS : 4;
	for (i = 0; i < num; i++) hub.port[i].dev = devs[i];
	hubdev.name = "hub";
	hubdev.ops = &ops;
	hubdev.speed = USB_FULL;
	hubdev.mps0 = 8;
	return &hubdev;
}
