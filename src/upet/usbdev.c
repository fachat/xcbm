/*
 * USB devices: common device functions, and the devices on the bus as given
 * with the -U options. See usbdev.h
 */

#include <stdio.h>
#include <string.h>

#include "log.h"
#include "config.h"
#include "usbdev.h"
#include "types.h"
#include "alarm.h"
#include "max3421e.h"

#ifndef T_RESPONSE
#define	T_RESPONSE	200	/* us */
#endif

uint64_t usb_clock;
unsigned int usb_response_time = T_RESPONSE;

/* stages of a control transfer */
enum { ST_IDLE, ST_GET, ST_DATA_IN, ST_DATA_OUT, ST_STATUS, ST_STALL };

/* ------------------------------------------------------------------- */
/* device core */

void usbdev_reset(usbdev_t *dev) {
	dev->ready = 1;
	dev->address = 0;
	dev->config = 0;
	dev->tog_in = dev->tog_out = 0;
	dev->stage = ST_IDLE;
	if (dev->ops->reset) dev->ops->reset(dev);
}

static int control(usbdev_t *dev) {
	const uint8_t *s = dev->setup;
	int rv;

	if (s[SETUP_TYPE] == 0x00 && s[SETUP_REQ] == USB_REQ_SET_ADDRESS) {
		dev->address = s[SETUP_VALUE] & 0x7f;
		logout(0, "USB %s: address %d", dev->name, dev->address);
		return 0;
	}
	rv = dev->ops->control(dev, s, dev->data);
	if (rv == USB_PENDING) return rv;
	logout(0, "USB %s: request %02x %02x value=%04x index=%04x length=%d -> %d", dev->name,
		s[SETUP_TYPE], s[SETUP_REQ], setup_word(s, SETUP_VALUE),
		setup_word(s, SETUP_INDEX), setup_word(s, SETUP_LENGTH), rv);
	if (rv < 0) return rv;

	if (s[SETUP_TYPE] == 0x00 && s[SETUP_REQ] == USB_REQ_SET_CONFIG) {
		dev->config = s[SETUP_VALUE];
		dev->tog_in = dev->tog_out = 0;
	} else if (s[SETUP_TYPE] == 0x01 && s[SETUP_REQ] == USB_REQ_SET_INTERFACE) {
		dev->tog_in = dev->tog_out = 0;
	} else if (s[SETUP_TYPE] == 0x02 && s[SETUP_REQ] == USB_REQ_CLEAR_FEATURE) {
		unsigned int bit = 1u << (s[SETUP_INDEX] & 0x0f);
		if (s[SETUP_INDEX] & 0x80) dev->tog_in &= ~bit;
		else dev->tog_out &= ~bit;
	}
	return rv;
}

static int ep0_stall(usbdev_t *dev, int rv) {
	if (rv != USB_PENDING) dev->stage = ST_STALL;
	return rv;
}

/* An emulated device needs some time for a request, like a real one, and
   answers with NAK until then. Real devices have their own timing */
static int busy(usbdev_t *dev) {
	return !dev->ops->service && usb_clock - dev->setup_time < usb_response_time;
}

static int ep0_token(usbdev_t *dev, int pid, uint8_t *data, int len, int *toggle) {
	int wlength, rv, n;

	if (pid == USB_PID_SETUP) {
		memcpy(dev->setup, data, 8);
		wlength = setup_word(dev->setup, SETUP_LENGTH);
		dev->len = dev->pos = 0;
		dev->tog0 = 1;
		dev->setup_time = usb_clock;
		if (dev->setup[SETUP_TYPE] & 0x80) dev->stage = ST_GET;
		else if (wlength > USB_CTRL_MAX) dev->stage = ST_STALL;
		else dev->stage = wlength ? ST_DATA_OUT : ST_STATUS;
		return 0;
	}

	wlength = setup_word(dev->setup, SETUP_LENGTH);

	switch (dev->stage) {
	case ST_GET:
		if (pid != USB_PID_IN) break;
		if (busy(dev)) return USB_NAK;
		rv = control(dev);
		if (rv < 0) return ep0_stall(dev, rv);
		dev->len = rv < wlength ? rv : wlength;
		dev->stage = ST_DATA_IN;
		/* fall through */
	case ST_DATA_IN:
		if (pid == USB_PID_HSOUT) {
			dev->stage = ST_IDLE;
			return 0;
		}
		if (pid != USB_PID_IN) break;
		n = dev->len - dev->pos;
		if (n < 0) break;		/* everything has been sent */
		if (n > dev->mps0) n = dev->mps0;
		memcpy(data, dev->data + dev->pos, n);
		dev->pos += n;
		/* a short packet ends the data, or getting all that was requested */
		if (n < dev->mps0 || dev->pos >= wlength) dev->pos = dev->len + 1;
		*toggle = dev->tog0;
		dev->tog0 ^= 1;
		return n;
	case ST_DATA_OUT:
		if (pid != USB_PID_OUT) break;
		if (*toggle != dev->tog0) return 0;	/* sent again */
		n = wlength - dev->pos;
		if (len > n) len = n;
		memcpy(dev->data + dev->pos, data, len);
		dev->pos += len;
		dev->tog0 ^= 1;
		if (dev->pos >= wlength) dev->stage = ST_STATUS;
		return 0;
	case ST_STATUS:
		if (pid != USB_PID_HSIN && pid != USB_PID_IN) break;
		if (busy(dev)) return USB_NAK;
		rv = control(dev);
		if (rv < 0) return ep0_stall(dev, rv);
		dev->stage = ST_IDLE;
		*toggle = 1;
		return 0;
	}
	dev->stage = ST_STALL;
	return USB_STALL;
}

int usbdev_token(usbdev_t *dev, int pid, int ep, uint8_t *data, int len, int *toggle) {
	unsigned int bit = 1u << ep;
	int rv;

	if (ep == 0) return ep0_token(dev, pid, data, len, toggle);
	if (!dev->config) return USB_GONE;

	switch (pid) {
	case USB_PID_IN:
		if (!dev->ops->in) return USB_STALL;
		rv = dev->ops->in(dev, ep, data);
		if (rv >= 0) {
			*toggle = (dev->tog_in & bit) != 0;
			dev->tog_in ^= bit;
		}
		return rv;
	case USB_PID_OUT:
		if (!dev->ops->out) return USB_STALL;
		/* data that has already been received is only acknowledged */
		if (*toggle != ((dev->tog_out & bit) != 0)) return 0;
		rv = dev->ops->out(dev, ep, data, len);
		if (rv >= 0) dev->tog_out ^= bit;
		return rv;
	}
	return USB_GONE;
}

static int string_desc(const char *s, uint8_t *data) {
	int n = 2;
	while (*s && n < 254) {
		data[n++] = *s++;
		data[n++] = 0;
	}
	data[0] = n;
	data[1] = 3;
	return n;
}

int usbdev_std_control(usbdev_t *dev, const usb_desc_t *desc, const uint8_t *setup, uint8_t *data) {
	int index = setup[SETUP_VALUE], i;

	if (setup[SETUP_TYPE] & 0x60) return USB_STALL;

	switch (setup[SETUP_REQ]) {
	case USB_REQ_GET_STATUS:
		data[0] = data[1] = 0;
		return 2;
	case USB_REQ_CLEAR_FEATURE:
	case USB_REQ_SET_FEATURE:
		return 0;
	case USB_REQ_GET_DESCRIPTOR:
		if (setup[SETUP_TYPE] != 0x80) return USB_STALL;
		switch (setup[SETUP_VALUE + 1]) {
		case 1:
			memcpy(data, desc->device, 18);
			return 18;
		case 2:
			if (index) return USB_STALL;
			i = desc->config[2] | (desc->config[3] << 8);
			memcpy(data, desc->config, i);
			return i;
		case 3:
			if (index == 0) {
				/* languages: US English */
				memcpy(data, "\x04\x03\x09\x04", 4);
				return 4;
			}
			for (i = 1; desc->strings[i - 1]; i++)
				if (i == index) return string_desc(desc->strings[i - 1], data);
		}
		return USB_STALL;
	case USB_REQ_GET_CONFIG:
		data[0] = dev->config;
		return 1;
	case USB_REQ_SET_CONFIG:
		/* there is only configuration 1 */
		return index <= 1 ? 0 : USB_STALL;
	case USB_REQ_GET_INTERFACE:
		data[0] = 0;
		return 1;
	case USB_REQ_SET_INTERFACE:
		return index == 0 ? 0 : USB_STALL;
	}
	return USB_STALL;
}

/* ------------------------------------------------------------------- */
/* the bus */

static usbdev_t *devs[USBHUB_MAXPORTS];
static const char *specs[USBHUB_MAXPORTS];
static int num_devs, num_specs, want_hub;
static usbdev_t *root;
static int plugged = 1;

int usb_option(const char *what) {
	int i;
	if (!strcmp(what, "hub")) {
		want_hub = 1;
		return 0;
	}
	if (strcmp(what, "kbd") && strcmp(what, "mouse") && strncmp(what, "host:", 5)) {
		fprintf(stderr, "Unknown USB device '%s' (use kbd, mouse, hub, host:vid:pid or host:bus.addr)\n", what);
		return -1;
	}
	for (i = 0; i < num_specs; i++) {
		if (!strcmp(what, specs[i])) {
			fprintf(stderr, "USB device '%s' given twice\n", what);
			return -1;
		}
	}
	if (num_specs == USBHUB_MAXPORTS) {
		fprintf(stderr, "Too many USB devices (max. %d)\n", USBHUB_MAXPORTS);
		return -1;
	}
	specs[num_specs++] = what;
	return 0;
}

static config_t usb_pars[] = {
	{ "usb", 'U', "device", usb_option, "Plug in a USB device, can be used multiple times: kbd, mouse (emulated), "
		"host:vid:pid, host:bus.addr (real device), hub (always use a hub)" },
	{ NULL }
};

void usb_init(void) {
	config_register(usb_pars);
}

int usb_start(void) {
	int i;

	for (i = 0; i < num_specs; i++) {
		usbdev_t *dev;
		if (!strcmp(specs[i], "kbd")) dev = usbhid_keyboard();
		else if (!strcmp(specs[i], "mouse")) dev = usbhid_mouse();
		else dev = usbhost_open(specs[i] + 5);
		if (!dev) return -1;
		devs[num_devs++] = dev;
	}
	if ((num_devs || want_hub) && !max3421e_is_fitted()) {
		fprintf(stderr, "-U needs the USB chip, ignoring -H -USB\n");
		max3421e_set_fitted(1);
	}
	/* there is only one USB port, so more devices need a hub */
	if (want_hub || num_devs > 1) root = usbhub_new(devs, num_devs);
	else if (num_devs) root = devs[0];
	return 0;
}

int usb_num_devices(void) {
	return num_devs;
}

usbdev_t *usb_device(int i) {
	return devs[i];
}

int usb_root_speed(void) {
	return (root && plugged && !root->gone) ? root->speed : -1;
}

void usb_bus_reset(void) {
	if (usb_root_speed() >= 0) usbdev_reset(root);
}

usbdev_t *usb_route(int address, int *behind_hub) {
	*behind_hub = 0;
	if (usb_root_speed() < 0 || !root->ready) return NULL;
	if (root->address == address) return root;
	if (!root->ops->route) return NULL;
	*behind_hub = 1;
	return root->ops->route(root, address);
}

int usb_service(void) {
	static uint64_t last;
	int i, needed = 0;
	int due = usb_clock - last >= 1000 || usb_clock < last;
	if (due) last = usb_clock;
	for (i = 0; i < num_devs; i++) {
		if (devs[i]->ops->service) {
			needed = 1;
			if (due) devs[i]->ops->service(devs[i]);
		}
	}
	return needed;
}

int usb_is_plugged(void) {
	return plugged;
}

void usb_set_plugged(int flag) {
	int i;
	if (!root || flag == plugged) return;
	plugged = flag;
	root->ready = 0;
	for (i = 0; i < num_devs; i++) {
		devs[i]->ready = 0;
		if (flag && devs[i]->ops->plug) devs[i]->ops->plug(devs[i]);
	}
}
