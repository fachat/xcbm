/*
 * Real USB device of the host computer (-U host:vid:pid, -U host:bus.addr)
 *
 * libusb is loaded at runtime (like SDL2), and the few definitions needed
 * from its stable ABI are below, so it is neither required to build nor to
 * run the emulator without this option. Linux only.
 *
 * While the emulator uses the device, the host does not: its kernel driver is
 * detached, and attached again at the end.
 *
 * All transfers are asynchronous. A control request returns USB_PENDING until
 * it is done, the emulated chip shows "busy" as long. On an interrupt or bulk
 * IN endpoint, one transfer waits for data, and the emulated host gets a NAK
 * in the meantime. The next one is only started when the data has been
 * fetched, so a mouse adds up its movements as it does with a slow host.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "usbdev.h"

#ifndef __linux__

usbdev_t *usbhost_open(const char *spec) {
	fprintf(stderr, "USB device host:%s: real USB devices are only supported on Linux\n", spec);
	return NULL;
}

#else

#include <dlfcn.h>
#include <signal.h>
#include <sys/time.h>

/* ------ libusb-1.0 ABI ------ */

typedef struct libusb_context libusb_context;
typedef struct libusb_device libusb_device;
typedef struct libusb_device_handle libusb_device_handle;

/* only accessed as bytes, but 16 bit values are in host byte order */
typedef struct {
	uint8_t bLength, bDescriptorType;
	uint16_t bcdUSB;
	uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
	uint16_t idVendor, idProduct, bcdDevice;
	uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} libusb_device_descriptor;

typedef struct libusb_transfer {
	libusb_device_handle *dev_handle;
	uint8_t flags;
	unsigned char endpoint;
	unsigned char type;
	unsigned int timeout;
	int status;
	int length;
	int actual_length;
	void (*callback)(struct libusb_transfer *transfer);
	void *user_data;
	unsigned char *buffer;
	int num_iso_packets;
} libusb_transfer;

enum { TYPE_CONTROL = 0, TYPE_BULK = 2, TYPE_INTERRUPT = 3 };
enum { STATUS_COMPLETED = 0, STATUS_ERROR, STATUS_TIMED_OUT, STATUS_CANCELLED,
	STATUS_STALL, STATUS_NO_DEVICE, STATUS_OVERFLOW };
enum { SPEED_LOW = 1, SPEED_FULL = 2 };
#define	ERROR_ACCESS	(-3)
#define	ERROR_NO_DEVICE	(-4)

static struct {
	int (*init)(libusb_context **ctx);
	ssize_t (*get_device_list)(libusb_context *ctx, libusb_device ***list);
	void (*free_device_list)(libusb_device **list, int unref);
	int (*get_device_descriptor)(libusb_device *dev, libusb_device_descriptor *desc);
	uint8_t (*get_bus_number)(libusb_device *dev);
	uint8_t (*get_device_address)(libusb_device *dev);
	int (*get_device_speed)(libusb_device *dev);
	int (*open)(libusb_device *dev, libusb_device_handle **handle);
	void (*close)(libusb_device_handle *handle);
	int (*get_configuration)(libusb_device_handle *handle, int *config);
	int (*set_configuration)(libusb_device_handle *handle, int config);
	int (*set_auto_detach_kernel_driver)(libusb_device_handle *handle, int enable);
	int (*claim_interface)(libusb_device_handle *handle, int ifc);
	int (*release_interface)(libusb_device_handle *handle, int ifc);
	int (*set_interface_alt_setting)(libusb_device_handle *handle, int ifc, int alt);
	int (*clear_halt)(libusb_device_handle *handle, unsigned char endpoint);
	int (*control_transfer)(libusb_device_handle *handle, uint8_t type, uint8_t request,
		uint16_t value, uint16_t index, unsigned char *data, uint16_t length, unsigned int timeout);
	libusb_transfer *(*alloc_transfer)(int iso_packets);
	int (*submit_transfer)(libusb_transfer *transfer);
	int (*cancel_transfer)(libusb_transfer *transfer);
	int (*handle_events_timeout)(libusb_context *ctx, struct timeval *tv);
	const char *(*error_name)(int error);
} lib;

static int load_libusb(void) {
	static int loaded;
	void *so;
	if (loaded) return 0;
	so = dlopen("libusb-1.0.so.0", RTLD_NOW);
	if (!so) {
		fprintf(stderr, "Real USB devices need libusb-1.0: %s\n", dlerror());
		return -1;
	}
#define	LOAD(fn) \
	do { \
		*(void **)(&lib.fn) = dlsym(so, "libusb_" #fn); \
		if (!lib.fn) { \
			fprintf(stderr, "libusb_" #fn " not found in libusb-1.0\n"); \
			dlclose(so); \
			return -1; \
		} \
	} while (0)
	LOAD(init); LOAD(get_device_list); LOAD(free_device_list);
	LOAD(get_device_descriptor); LOAD(get_bus_number); LOAD(get_device_address);
	LOAD(get_device_speed); LOAD(open); LOAD(close);
	LOAD(get_configuration); LOAD(set_configuration);
	LOAD(set_auto_detach_kernel_driver); LOAD(claim_interface); LOAD(release_interface);
	LOAD(set_interface_alt_setting); LOAD(clear_halt); LOAD(control_transfer);
	LOAD(alloc_transfer); LOAD(submit_transfer); LOAD(cancel_transfer);
	LOAD(handle_events_timeout); LOAD(error_name);
#undef LOAD
	loaded = 1;
	return 0;
}

/* ------------------------------------------------------------------- */

#define	MAX_EP		32		/* number + 16 for IN */
#define	EP_BUF		64		/* the MAX3421E has a FIFO of 64 bytes */

typedef struct {
	libusb_transfer *t;
	int busy;			/* submitted */
	int done;			/* result has not been fetched yet */
	int status;
	int type, mps;			/* from the endpoint descriptor, mps 0 = no endpoint */
	uint8_t buf[EP_BUF];
} endpoint_t;

typedef struct {
	usbdev_t dev;
	char spec[40], name[48];
	libusb_device_handle *handle;
	int config;			/* active configuration */
	uint32_t interfaces;		/* claimed */
	endpoint_t ep[MAX_EP];
	libusb_transfer *ctrl;
	int ctrl_busy, ctrl_done;
	uint8_t ctrl_buf[8 + USB_CTRL_MAX];
} host_t;

static libusb_context *ctx;
static host_t *hosts[USBHUB_MAXPORTS];
static int num_hosts;
static volatile sig_atomic_t quit_signal;

static void pump(long usec) {
	struct timeval tv = { 0, usec };
	lib.handle_events_timeout(ctx, &tv);
}

static void device_gone(host_t *h) {
	if (!h->dev.gone) logout(1, "USB %s: device has been removed", h->name);
	h->dev.gone = 1;
	h->dev.ready = 0;
}

/* returns 0 if ok */
static int check(host_t *h, const char *what, int err) {
	if (err >= 0) return 0;
	logout(1, "USB %s: %s: %s", h->name, what, lib.error_name(err));
	if (err == ERROR_NO_DEVICE) device_gone(h);
	return -1;
}

static void ep_callback(libusb_transfer *t) {
	endpoint_t *e = t->user_data;
	e->busy = 0;
	e->done = 1;
	e->status = t->status;
}

static void ctrl_callback(libusb_transfer *t) {
	host_t *h = t->user_data;
	h->ctrl_busy = 0;
	h->ctrl_done = 1;
}

/* stop all transfers, and drop their results */
static void cancel_all(host_t *h) {
	int i, busy, tries;
	for (tries = 0; tries < 100; tries++) {
		busy = h->ctrl_busy;
		if (h->ctrl_busy && !tries) lib.cancel_transfer(h->ctrl);
		for (i = 0; i < MAX_EP; i++) {
			if (!h->ep[i].busy) continue;
			busy = 1;
			if (!tries) lib.cancel_transfer(h->ep[i].t);
		}
		if (!busy) break;
		pump(10000);
	}
	h->ctrl_done = 0;
	for (i = 0; i < MAX_EP; i++) h->ep[i].done = 0;
}

static void release(host_t *h) {
	int i;
	cancel_all(h);
	for (i = 0; i < 32; i++)
		if (h->interfaces & (1u << i)) lib.release_interface(h->handle, i);
	h->interfaces = 0;
}

/* read the active configuration, claim its interfaces and find the endpoints */
static int claim(host_t *h) {
	uint8_t desc[USB_CTRL_MAX];
	int i, n = 0, pos, err;

	h->config = 0;
	if (check(h, "get configuration", lib.get_configuration(h->handle, &h->config))) return -1;
	if (!h->config) {
		if (check(h, "set configuration", lib.set_configuration(h->handle, 1))) return -1;
		h->config = 1;
	}
	/* the index is not always the number of the configuration - 1 */
	for (i = 0; i < 8; i++) {
		n = lib.control_transfer(h->handle, 0x80, USB_REQ_GET_DESCRIPTOR, 0x0200 | i, 0,
			desc, sizeof(desc), 1000);
		if (n < 9) break;
		if (desc[5] == h->config) break;
	}
	if (n < 9 || desc[5] != h->config) {
		logout(1, "USB %s: cannot read the configuration", h->name);
		return -1;
	}
	for (i = 0; i < MAX_EP; i++) h->ep[i].mps = 0;
	for (pos = 0; pos + 2 <= n && desc[pos] >= 2 && pos + desc[pos] <= n; pos += desc[pos]) {
		uint8_t *d = desc + pos;
		if (d[1] == 4 && d[0] >= 9 && d[2] < 32 && !(h->interfaces & (1u << d[2]))) {
			err = lib.claim_interface(h->handle, d[2]);
			if (err < 0) {
				fprintf(stderr, "USB device host:%s: cannot use interface %d: %s\n",
					h->spec, d[2], lib.error_name(err));
				return -1;
			}
			h->interfaces |= 1u << d[2];
		} else if (d[1] == 5 && d[0] >= 7) {
			endpoint_t *e = &h->ep[(d[2] & 0x0f) | ((d[2] & 0x80) ? 16 : 0)];
			e->type = d[3] & 3;
			e->mps = (d[4] | (d[5] << 8)) & 0x7ff;
			if (e->type != TYPE_BULK && e->type != TYPE_INTERRUPT) e->mps = 0;
			if (e->mps > EP_BUF) {
				logout(1, "USB %s: packets of %d bytes on endpoint %02x are not supported",
					h->name, e->mps, d[2]);
				e->mps = 0;
			}
		}
	}
	return 0;
}

/* find and open the device. Returns 0 if ok */
static int open_device(host_t *h) {
	unsigned int a, b;
	libusb_device **list, *found = NULL;
	libusb_device_descriptor desc;
	ssize_t n, i;
	int by_id, err, speed, end = 0;

	if (sscanf(h->spec, "%4x:%4x%n", &a, &b, &end) == 2 && !h->spec[end]) {
		by_id = 1;
	} else if (end = 0, sscanf(h->spec, "%3u.%3u%n", &a, &b, &end) == 2 && !h->spec[end]) {
		by_id = 0;
	} else {
		fprintf(stderr, "USB device host:%s: use host:vid:pid (hex) or host:bus.addr, see lsusb\n", h->spec);
		return -1;
	}

	n = lib.get_device_list(ctx, &list);
	for (i = 0; i < n && !found; i++) {
		if (by_id) {
			if (lib.get_device_descriptor(list[i], &desc) == 0 &&
			    desc.idVendor == a && desc.idProduct == b) found = list[i];
		} else if (lib.get_bus_number(list[i]) == a && lib.get_device_address(list[i]) == b) {
			found = list[i];
		}
	}
	if (!found) {
		fprintf(stderr, "USB device host:%s not found\n", h->spec);
		if (n >= 0) lib.free_device_list(list, 1);
		return -1;
	}
	lib.get_device_descriptor(found, &desc);
	speed = lib.get_device_speed(found);
	err = lib.open(found, &h->handle);
	lib.free_device_list(list, 1);
	if (err < 0) {
		fprintf(stderr, "Cannot open USB device host:%s: %s\n", h->spec, lib.error_name(err));
		if (err == ERROR_ACCESS)
			fprintf(stderr, "To allow access, create /etc/udev/rules.d/70-xupet.rules with\n"
				"  SUBSYSTEM==\"usb\", ATTR{idVendor}==\"%04x\", ATTR{idProduct}==\"%04x\", MODE=\"0666\"\n"
				"then run 'sudo udevadm control --reload', and plug the device in again\n",
				desc.idVendor, desc.idProduct);
		h->handle = NULL;
		return -1;
	}
	if (desc.bDeviceClass == 9) {
		fprintf(stderr, "USB device host:%s is a hub, use the devices behind it instead\n", h->spec);
		lib.close(h->handle);
		h->handle = NULL;
		return -1;
	}
	if (speed > SPEED_FULL)
		logout(1, "USB %s: not a full or low speed device, may not work", h->name);
	h->dev.speed = speed == SPEED_LOW ? USB_LOW : USB_FULL;
	/* packet size for the emulated side, does not depend on the real one */
	h->dev.mps0 = desc.bMaxPacketSize0;
	if (h->dev.mps0 != 8 && h->dev.mps0 != 16 && h->dev.mps0 != 32) h->dev.mps0 = 64;

	lib.set_auto_detach_kernel_driver(h->handle, 1);
	if (claim(h)) {
		release(h);
		lib.close(h->handle);
		h->handle = NULL;
		return -1;
	}
	h->dev.gone = 0;
	logout(0, "USB %s: opened, id %04x:%04x, %s speed, configuration %d", h->name,
		desc.idVendor, desc.idProduct, h->dev.speed == USB_LOW ? "low" : "full", h->config);
	return 0;
}

/* ------------------------------------------------------------------- */

static void host_reset(usbdev_t *dev) {
	host_t *h = dev->priv;
	int i;
	/* the real device is not reset, as it might get another address then.
	   Data from before the reset is dropped */
	for (i = 0; i < MAX_EP; i++) h->ep[i].done = 0;
}

static int host_control(usbdev_t *dev, const uint8_t *setup, uint8_t *data) {
	host_t *h = dev->priv;
	int wlength = setup_word(setup, SETUP_LENGTH), len;
	libusb_transfer *t = h->ctrl;

	if (!h->handle || dev->gone) return USB_GONE;

	/* these need to be known by the kernel resp. libusb */
	if (setup[SETUP_TYPE] == 0x00 && setup[SETUP_REQ] == USB_REQ_SET_CONFIG) {
		int config = setup[SETUP_VALUE];
		if (config == h->config || config == 0) return 0;
		release(h);
		if (check(h, "set configuration", lib.set_configuration(h->handle, config)) || claim(h))
			return USB_STALL;
		return 0;
	}
	if (setup[SETUP_TYPE] == 0x01 && setup[SETUP_REQ] == USB_REQ_SET_INTERFACE) {
		return check(h, "set interface", lib.set_interface_alt_setting(h->handle,
			setup[SETUP_INDEX], setup[SETUP_VALUE])) ? USB_STALL : 0;
	}
	if (setup[SETUP_TYPE] == 0x02 && setup[SETUP_REQ] == USB_REQ_CLEAR_FEATURE &&
	    setup_word(setup, SETUP_VALUE) == 0) {
		return check(h, "clear halt", lib.clear_halt(h->handle, setup[SETUP_INDEX])) ? USB_STALL : 0;
	}

	if (h->ctrl_busy) pump(0);
	if (h->ctrl_done && !memcmp(h->ctrl_buf, setup, 8)) {
		h->ctrl_done = 0;
		switch (t->status) {
		case STATUS_COMPLETED:
			if (!(setup[SETUP_TYPE] & 0x80)) return 0;
			len = t->actual_length < wlength ? t->actual_length : wlength;
			memcpy(data, h->ctrl_buf + 8, len);
			return len;
		case STATUS_STALL:
			return USB_STALL;
		case STATUS_NO_DEVICE:
			device_gone(h);
			break;
		}
		return USB_GONE;
	}
	if (h->ctrl_busy) {
		/* the emulated host has given up on the last request? */
		if (memcmp(h->ctrl_buf, setup, 8)) lib.cancel_transfer(t);
		return USB_PENDING;
	}

	h->ctrl_done = 0;
	if (wlength > USB_CTRL_MAX) wlength = USB_CTRL_MAX;
	memcpy(h->ctrl_buf, setup, 8);
	if (!(setup[SETUP_TYPE] & 0x80)) memcpy(h->ctrl_buf + 8, data, wlength);
	t->dev_handle = h->handle;
	t->flags = 0;
	t->endpoint = 0;
	t->type = TYPE_CONTROL;
	t->timeout = 1000;
	t->length = 8 + wlength;
	t->callback = ctrl_callback;
	t->user_data = h;
	t->buffer = h->ctrl_buf;
	if (check(h, "control transfer", lib.submit_transfer(t))) return USB_GONE;
	h->ctrl_busy = 1;
	return USB_PENDING;
}

static int submit_ep(host_t *h, int address, int len) {
	endpoint_t *e = &h->ep[(address & 0x0f) | ((address & 0x80) ? 16 : 0)];
	libusb_transfer *t = e->t;
	t->dev_handle = h->handle;
	t->flags = 0;
	t->endpoint = address;
	t->type = e->type;
	t->timeout = 0;
	t->length = len;
	t->callback = ep_callback;
	t->user_data = e;
	t->buffer = e->buf;
	if (check(h, "transfer", lib.submit_transfer(t))) return -1;
	e->busy = 1;
	return 0;
}

/* result of a finished transfer */
static int ep_result(host_t *h, endpoint_t *e, int address) {
	e->done = 0;
	switch (e->status) {
	case STATUS_COMPLETED:
		return e->t->actual_length;
	case STATUS_STALL:
		lib.clear_halt(h->handle, address);
		return USB_STALL;
	case STATUS_NO_DEVICE:
		device_gone(h);
		break;
	}
	return USB_GONE;
}

static int host_in(usbdev_t *dev, int ep, uint8_t *data) {
	host_t *h = dev->priv;
	endpoint_t *e = &h->ep[ep + 16];
	int rv = USB_NAK;

	if (!h->handle || dev->gone) return USB_GONE;
	if (!e->mps) return USB_STALL;
	if (e->busy) pump(0);
	if (e->done) {
		rv = ep_result(h, e, ep | 0x80);
		if (rv > 0) memcpy(data, e->buf, rv);
	}
	/* get the next data in the background */
	if (!e->busy && !dev->gone && submit_ep(h, ep | 0x80, e->mps) && rv == USB_NAK) rv = USB_GONE;
	return rv;
}

static int host_out(usbdev_t *dev, int ep, const uint8_t *data, int len) {
	host_t *h = dev->priv;
	endpoint_t *e = &h->ep[ep];

	if (!h->handle || dev->gone) return USB_GONE;
	if (!e->mps) return USB_STALL;
	if (e->busy) pump(0);
	if (e->busy) return USB_PENDING;
	if (e->done) {
		int rv = ep_result(h, e, ep);
		return rv < 0 ? rv : 0;
	}
	memcpy(e->buf, data, len);
	return submit_ep(h, ep, len) ? USB_GONE : USB_PENDING;
}

static void host_service(usbdev_t *dev) {
	host_t *h = dev->priv;
	int i;
	if (quit_signal) exit(EXIT_SUCCESS);	/* runs host_exit() */
	if (!h->handle || dev->gone) return;
	/* notice when the device is unplugged */
	pump(0);
	for (i = 0; i < MAX_EP; i++)
		if (h->ep[i].done && h->ep[i].status == STATUS_NO_DEVICE) device_gone(h);
}

static void host_close(usbdev_t *dev) {
	host_t *h = dev->priv;
	if (!h->handle) return;
	release(h);			/* attaches the kernel driver again */
	lib.close(h->handle);
	h->handle = NULL;
}

/* plugged in again: look for the device if it has been removed */
static void host_plug(usbdev_t *dev) {
	host_t *h = dev->priv;
	if (h->handle && !dev->gone) return;
	host_close(dev);
	if (open_device(h)) dev->gone = 1;
}

static const usbdev_ops_t ops = {
	.reset = host_reset, .control = host_control, .in = host_in, .out = host_out,
	.service = host_service, .plug = host_plug, .close = host_close
};

static void host_exit(void) {
	int i;
	for (i = 0; i < num_hosts; i++) host_close(&hosts[i]->dev);
}

/* give the device back to the host when the emulator is terminated */
static void quit_handler(int sig) {
	quit_signal = 1;
	signal(sig, SIG_DFL);	/* the second one kills, in case we are stuck */
}

usbdev_t *usbhost_open(const char *spec) {
	host_t *h;
	int i, err;

	if (load_libusb()) return NULL;
	if (!ctx && (err = lib.init(&ctx)) < 0) {
		fprintf(stderr, "Cannot initialise libusb: %s\n", lib.error_name(err));
		return NULL;
	}

	h = calloc(1, sizeof(*h));
	if (!h) return NULL;
	snprintf(h->spec, sizeof(h->spec), "%s", spec);
	snprintf(h->name, sizeof(h->name), "host:%s", h->spec);
	h->dev.name = h->name;
	h->dev.ops = &ops;
	h->dev.priv = h;
	h->ctrl = lib.alloc_transfer(0);
	for (i = 0; i < MAX_EP; i++) h->ep[i].t = lib.alloc_transfer(0);
	if (open_device(h)) {
		free(h);
		return NULL;
	}
	if (!num_hosts) {
		atexit(host_exit);
		signal(SIGTERM, quit_handler);
		signal(SIGHUP, quit_handler);
	}
	hosts[num_hosts++] = h;
	return &h->dev;
}

#endif
