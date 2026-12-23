/*
 * Emulated USB keyboard and mouse (low speed HID devices with boot protocol)
 */

#include <string.h>

#include "log.h"
#include "usbdev.h"

#define	QUEUE	256

#define	HID_GET_REPORT		1
#define	HID_GET_IDLE		2
#define	HID_GET_PROTOCOL	3
#define	HID_SET_REPORT		9
#define	HID_SET_IDLE		10
#define	HID_SET_PROTOCOL	11

/* common for both */
typedef struct {
	usb_desc_t desc;
	const uint8_t *report_desc;
	int report_desc_len;
	int protocol;		/* 0 = boot, 1 = report */
	int idle;		/* in 4 ms, 0 = only report changes */
	uint64_t last;		/* time of the last report */
	void (*report)(uint8_t *data);	/* get current state */
	int len;		/* length in report protocol */
	int boot_len;		/* length in boot protocol */
} hid_t;

static usbdev_t kbd, mouse;


/* ------------------------------------------------------------------- */

static const uint8_t kbd_device[18] = {
	18, 1, 0x10, 0x01, 0, 0, 0, 8,
	0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 1, 2, 0, 1
};
static const uint8_t kbd_report[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01,		/* keyboard */
	0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
	0x75, 0x01, 0x95, 0x08, 0x81, 0x02,		/* 8 modifier bits */
	0x95, 0x01, 0x75, 0x08, 0x81, 0x01,		/* reserved byte */
	0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05,
	0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01,	/* 5 LEDs */
	0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, 0xff, 0x00,
	0x05, 0x07, 0x19, 0x00, 0x29, 0xff, 0x81, 0x00,	/* 6 keys */
	0xc0
};
static const uint8_t kbd_config[] = {
	9, 2, 34, 0, 1, 1, 0, 0xa0, 50,
	9, 4, 0, 0, 1, 3, 1, 1, 0,
	9, 0x21, 0x10, 0x01, 0, 1, 0x22, sizeof(kbd_report), 0,
	7, 5, 0x81, 3, 8, 0, 10
};
static const char *const kbd_strings[] = { "xupet", "USB Keyboard", NULL };

static const uint8_t mouse_device[18] = {
	18, 1, 0x10, 0x01, 0, 0, 0, 8,
	0x09, 0x12, 0x02, 0x00, 0x00, 0x01, 1, 2, 0, 1
};
static const uint8_t mouse_report[] = {
	0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00,	/* mouse */
	0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
	0x95, 0x03, 0x75, 0x01, 0x81, 0x02,		/* 3 buttons */
	0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
	0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,	/* x, y, wheel */
	0xc0, 0xc0
};
static const uint8_t mouse_config[] = {
	9, 2, 34, 0, 1, 1, 0, 0xa0, 50,
	9, 4, 0, 0, 1, 3, 1, 2, 0,
	9, 0x21, 0x10, 0x01, 0, 1, 0x22, sizeof(mouse_report), 0,
	7, 5, 0x81, 3, 4, 0, 10
};
static const char *const mouse_strings[] = { "xupet", "USB Mouse", NULL };

/* ------------------------------------------------------------------- */

static int hid_control(usbdev_t *dev, const uint8_t *setup, uint8_t *data) {
	hid_t *h = dev->priv;
	int value = setup_word(setup, SETUP_VALUE);

	if (setup[SETUP_TYPE] == 0x81 && setup[SETUP_REQ] == USB_REQ_GET_DESCRIPTOR) {
		if ((value >> 8) == 0x21) {
			memcpy(data, h->desc.config + 18, 9);
			return 9;
		}
		if ((value >> 8) == 0x22) {
			memcpy(data, h->report_desc, h->report_desc_len);
			return h->report_desc_len;
		}
		return USB_STALL;
	}
	if (setup[SETUP_TYPE] == 0xa1) {
		switch (setup[SETUP_REQ]) {
		case HID_GET_REPORT:
			if ((value >> 8) != 1) return USB_STALL;
			h->report(data);
			return h->protocol ? h->len : h->boot_len;
		case HID_GET_IDLE:
			data[0] = h->idle;
			return 1;
		case HID_GET_PROTOCOL:
			data[0] = h->protocol;
			return 1;
		}
		return USB_STALL;
	}
	if (setup[SETUP_TYPE] == 0x21) {
		switch (setup[SETUP_REQ]) {
		case HID_SET_REPORT:
			if (dev == &kbd) logout(0, "USB keyboard: LEDs %02x", data[0]);
			return 0;
		case HID_SET_IDLE:
			h->idle = value >> 8;
			/* Some keyboards now report their state once. This one does
			   not, and only sends the first report when a key is pressed,
			   as this is the more difficult case for the driver */
			return 0;
		case HID_SET_PROTOCOL:
			if (value > 1)
				logout(1, "USB %s: SET_PROTOCOL with invalid protocol %d, using the report protocol",
					dev->name, value);
			h->protocol = value != 0;
			logout(0, "USB %s: %s protocol", dev->name, h->protocol ? "report" : "boot");
			return 0;
		}
		return USB_STALL;
	}
	return usbdev_std_control(dev, &h->desc, setup, data);
}

/* no change: NAK, or the same again if the idle time is over */
static int hid_idle(hid_t *h, uint8_t *data) {
	if (!h->idle || usb_clock - h->last < h->idle * 4000u) return USB_NAK;
	h->last = usb_clock;
	h->report(data);
	return h->protocol ? h->len : h->boot_len;
}

/* ------------------------------------------------------------------- */
/* keyboard: every change is one report in the queue, so that no key is lost
   even when it is pressed and released between two polls */

static uint8_t kbd_state[8];
static uint8_t kbd_queue[QUEUE][8];
static int kbd_head, kbd_count;

static void kbd_get(uint8_t *data) {
	memcpy(data, kbd_count ? kbd_queue[kbd_head] : kbd_state, 8);
}

static hid_t kbd_hid = {
	{ kbd_device, kbd_config, kbd_strings }, kbd_report, sizeof(kbd_report),
	1, 125, 0, kbd_get, 8, 8
};

static void kbd_changed(void) {
	if (!kbd.ready) return;		/* not plugged in, or not initialised */
	if (kbd_count == QUEUE) {
		logout(1, "USB keyboard: queue overflow");
		kbd_count--;		/* at least keep the current state */
	}
	memcpy(kbd_queue[(kbd_head + kbd_count++) % QUEUE], kbd_state, 8);
}

void usbhid_key(int usage, int pressed) {
	int i;

	if (usage >= 224 && usage <= 231) {
		uint8_t old = kbd_state[0], bit = 1 << (usage - 224);
		if (pressed) kbd_state[0] |= bit;
		else kbd_state[0] &= ~bit;
		if (old != kbd_state[0]) kbd_changed();
		return;
	}
	if (usage < 4 || usage > 221) return;
	for (i = 2; i < 8 && kbd_state[i] != usage; i++);
	if (pressed) {
		if (i < 8) return;	/* already pressed */
		for (i = 2; i < 8 && kbd_state[i]; i++);
		if (i == 8) return;	/* too many keys */
		kbd_state[i] = usage;
	} else {
		if (i == 8) return;
		/* close the gap, the list has no zero in between */
		memmove(kbd_state + i, kbd_state + i + 1, 7 - i);
		kbd_state[7] = 0;
	}
	kbd_changed();
}

void usbhid_release_all(void) {
	static const uint8_t none[8];
	if (!memcmp(kbd_state, none, 8)) return;
	memset(kbd_state, 0, 8);
	kbd_changed();
}

static void kbd_reset(usbdev_t *dev) {
	(void)dev;
	kbd_hid.protocol = 1;
	kbd_hid.idle = 125;
	kbd_hid.last = usb_clock;
	kbd_head = kbd_count = 0;
}

static int kbd_in(usbdev_t *dev, int ep, uint8_t *data) {
	(void)dev;
	if (ep != 1) return USB_STALL;
	if (!kbd_count) return hid_idle(&kbd_hid, data);
	memcpy(data, kbd_queue[kbd_head], 8);
	kbd_head = (kbd_head + 1) % QUEUE;
	kbd_count--;
	kbd_hid.last = usb_clock;
	return 8;
}

static const usbdev_ops_t kbd_ops = {
	.reset = kbd_reset, .control = hid_control, .in = kbd_in
};

usbdev_t *usbhid_keyboard(void) {
	kbd.name = "keyboard";
	kbd.ops = &kbd_ops;
	kbd.priv = &kbd_hid;
	kbd.speed = USB_LOW;
	kbd.mps0 = 8;
	return &kbd;
}

/* ------------------------------------------------------------------- */
/* mouse: movements are added up until they are fetched, but every change of
   the buttons gets its own report */

static struct mouse_event { int buttons, dx, dy, wheel; } mouse_queue[QUEUE];
static int mouse_head, mouse_count;
static int mouse_buttons;

static int clamp(int v) {
	return v > 127 ? 127 : v < -127 ? -127 : v;
}

static void mouse_get(uint8_t *data) {
	data[0] = mouse_buttons;
	data[1] = data[2] = data[3] = 0;
}

static hid_t mouse_hid = {
	{ mouse_device, mouse_config, mouse_strings }, mouse_report, sizeof(mouse_report),
	1, 0, 0, mouse_get, 4, 3
};

static struct mouse_event *mouse_event(void) {
	struct mouse_event *e;
	if (mouse_count == QUEUE) return &mouse_queue[(mouse_head + QUEUE - 1) % QUEUE];
	e = &mouse_queue[(mouse_head + mouse_count++) % QUEUE];
	memset(e, 0, sizeof(*e));
	e->buttons = mouse_buttons;
	return e;
}

void usbhid_mouse_move(int dx, int dy, int wheel) {
	struct mouse_event *e;
	if (!mouse.ready || !(dx || dy || wheel)) return;
	e = mouse_count ? &mouse_queue[(mouse_head + mouse_count - 1) % QUEUE] : mouse_event();
	e->dx += dx;
	e->dy += dy;
	e->wheel += wheel;
}

void usbhid_mouse_buttons(int buttons) {
	if (buttons == mouse_buttons) return;
	mouse_buttons = buttons;
	if (mouse.ready) mouse_event()->buttons = buttons;
}

static void mouse_reset(usbdev_t *dev) {
	(void)dev;
	mouse_hid.protocol = 1;
	mouse_hid.idle = 0;
	mouse_head = mouse_count = 0;
}

static int mouse_in(usbdev_t *dev, int ep, uint8_t *data) {
	struct mouse_event *e = &mouse_queue[mouse_head];
	int dx, dy, wheel;
	(void)dev;
	if (ep != 1) return USB_STALL;
	if (!mouse_count) return hid_idle(&mouse_hid, data);
	dx = clamp(e->dx);
	dy = clamp(e->dy);
	wheel = clamp(e->wheel);
	data[0] = e->buttons;
	data[1] = dx;
	data[2] = dy;
	data[3] = wheel;
	e->dx -= dx;
	e->dy -= dy;
	e->wheel -= wheel;
	/* the boot protocol has no wheel */
	if (!e->dx && !e->dy && (!e->wheel || !mouse_hid.protocol)) {
		mouse_head = (mouse_head + 1) % QUEUE;
		mouse_count--;
	}
	mouse_hid.last = usb_clock;
	return mouse_hid.protocol ? mouse_hid.len : mouse_hid.boot_len;
}

static const usbdev_ops_t mouse_ops = {
	.reset = mouse_reset, .control = hid_control, .in = mouse_in
};

usbdev_t *usbhid_mouse(void) {
	mouse.name = "mouse";
	mouse.ops = &mouse_ops;
	mouse.priv = &mouse_hid;
	mouse.speed = USB_LOW;
	mouse.mps0 = 8;
	return &mouse;
}
