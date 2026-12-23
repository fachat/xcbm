#ifndef UPET_USBDEV_H
#define UPET_USBDEV_H

#include <stdint.h>

/*
 * USB device model: what is plugged into the USB port of the MAX3421E.
 *
 * usbdev.c handles the parts that are common to all devices (addressing,
 * the stages of control transfers, data toggles), and the "bus", i.e. the
 * devices from the -U options and how they are connected. A device only
 * implements the operations in usbdev_ops.
 */

#define	USB_LOW		0
#define	USB_FULL	1

/* results of the device operations, besides a length >= 0 */
#define	USB_NAK		(-1)
#define	USB_STALL	(-2)
#define	USB_PENDING	(-3)	/* not finished yet, call again with the same parameters */
#define	USB_GONE	(-4)	/* no answer: the host sees a timeout */

/* token types, see usbdev_token() */
enum { USB_PID_SETUP, USB_PID_IN, USB_PID_OUT, USB_PID_HSIN, USB_PID_HSOUT };

/* offsets in the setup packet */
#define	SETUP_TYPE	0
#define	SETUP_REQ	1
#define	SETUP_VALUE	2
#define	SETUP_INDEX	4
#define	SETUP_LENGTH	6

#define	USB_REQ_GET_STATUS	0
#define	USB_REQ_CLEAR_FEATURE	1
#define	USB_REQ_SET_FEATURE	3
#define	USB_REQ_SET_ADDRESS	5
#define	USB_REQ_GET_DESCRIPTOR	6
#define	USB_REQ_GET_CONFIG	8
#define	USB_REQ_SET_CONFIG	9
#define	USB_REQ_GET_INTERFACE	10
#define	USB_REQ_SET_INTERFACE	11

#define	USB_CTRL_MAX	4096	/* maximum data stage */

typedef struct usbdev usbdev_t;

typedef struct {
	/* USB reset */
	void (*reset)(usbdev_t *dev);
	/* control request, except for SET_ADDRESS. IN: returns the length of the
	   data put into data; OUT: data has wLength bytes, returns 0 */
	int (*control)(usbdev_t *dev, const uint8_t *setup, uint8_t *data);
	/* IN / OUT on another endpoint (max. 64 bytes) */
	int (*in)(usbdev_t *dev, int ep, uint8_t *data);
	int (*out)(usbdev_t *dev, int ep, const uint8_t *data, int len);
	/* hubs: enabled device with this address behind the hub */
	usbdev_t *(*route)(usbdev_t *dev, int address);
	/* called every few ms if set (real devices) */
	void (*service)(usbdev_t *dev);
	/* the device is being plugged in (again) / emulator exit */
	void (*plug)(usbdev_t *dev);
	void (*close)(usbdev_t *dev);
} usbdev_ops_t;

struct usbdev {
	const char *name;
	const usbdev_ops_t *ops;
	void *priv;
	int speed;
	int mps0;		/* max. packet size of endpoint 0 */
	int gone;		/* a real device that has been removed */

	/* managed by usbdev.c */
	int ready;		/* has seen a reset, i.e. answers to tokens */
	int address, config;
	unsigned int tog_in, tog_out;	/* data toggles, one bit per endpoint */
	uint8_t setup[8];
	int stage, len, pos, tog0;
	uint64_t setup_time;	/* when the SETUP was received */
	uint8_t data[USB_CTRL_MAX];
};

static inline int setup_word(const uint8_t *setup, int ofs) {
	return setup[ofs] | (setup[ofs + 1] << 8);
}

/* current time in us of emulated time, set by the MAX3421E emulation */
extern uint64_t usb_clock;

/* time in us an emulated device needs to answer a control request */
extern unsigned int usb_response_time;

/* ------ device core ------ */

void usbdev_reset(usbdev_t *dev);

/*
 * One transaction. data/len is the data to send (SETUP, OUT) resp. the
 * buffer for the received data (IN, 64 bytes). toggle is the DATA0/1 PID sent
 * (OUT) resp. received (IN). Returns the length (IN), 0 (others), or USB_*.
 */
int usbdev_token(usbdev_t *dev, int pid, int ep, uint8_t *data, int len, int *toggle);

/* standard descriptors for the emulated devices */
typedef struct {
	const uint8_t *device;		/* 18 bytes */
	const uint8_t *config;		/* with total length */
	const char *const *strings;	/* index 1..., ends with NULL */
} usb_desc_t;

/* standard requests for the emulated devices, USB_STALL if unknown */
int usbdev_std_control(usbdev_t *dev, const usb_desc_t *desc, const uint8_t *setup, uint8_t *data);

/* ------ the bus ------ */

/* register the -U option */
void usb_init(void);
/* add a device as given in the -U option; returns 0 if ok */
int usb_option(const char *what);
/* open and connect the devices. Returns 0 if ok, -1 on error */
int usb_start(void);

int usb_num_devices(void);
usbdev_t *usb_device(int i);

/* speed of the device in the USB port, -1 = none */
int usb_root_speed(void);
void usb_bus_reset(void);
/* find the device for an address. *behind_hub is set to 1 if it is not
   directly in the USB port */
usbdev_t *usb_route(int address, int *behind_hub);

/* call the service function of the devices; returns 1 if there are any
   (i.e. this needs to be called regularly) */
int usb_service(void);

/* pull / plug the device (or hub) in the USB port */
void usb_set_plugged(int plugged);
int usb_is_plugged(void);

/* ------ the devices ------ */

/* usbhid.c: emulated keyboard and mouse (one each) */
usbdev_t *usbhid_keyboard(void);
usbdev_t *usbhid_mouse(void);

/* usage: HID key code, 224-231 are the modifiers */
void usbhid_key(int usage, int pressed);
void usbhid_release_all(void);
void usbhid_mouse_move(int dx, int dy, int wheel);
void usbhid_mouse_buttons(int buttons);

/* usbhub.c */
#define	USBHUB_MAXPORTS		7
usbdev_t *usbhub_new(usbdev_t **devs, int num);

/* usbhost.c: a real device, "vid:pid" or "bus.addr"; NULL on error (printed) */
usbdev_t *usbhost_open(const char *spec);

#endif
