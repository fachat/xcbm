/*
 * Fake libusb-1.0 for test_usb.c, with one low speed keyboard 1234:5678 on
 * bus 3, address 7. Transfers take a few calls of the event handler.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/types.h>

typedef struct transfer {
	void *handle; uint8_t flags; unsigned char endpoint, type; unsigned int timeout;
	int status, length, actual_length;
	void (*callback)(struct transfer *);
	void *user_data; unsigned char *buffer; int num_iso;
} transfer;

/* seen / controlled by the test */
int fake_claimed, fake_open, fake_gone, fake_set_reports, fake_open_error;
uint8_t fake_led;
static uint8_t report[8];
static int have_report, stall_next;

static transfer *active[4];
static int countdown[4];

static const uint8_t dev_desc[18] = { 18, 1, 0, 2, 0, 0, 0, 8, 0x34, 0x12, 0x78, 0x56, 0, 1, 0, 0, 0, 1 };
static const uint8_t cfg_desc[59] = {
	9, 2, 59, 0, 2, 1, 0, 0xa0, 50,
	9, 4, 0, 0, 1, 3, 1, 1, 0,  9, 0x21, 0x10, 1, 0, 1, 0x22, 65, 0,  7, 5, 0x81, 3, 8, 0, 10,
	9, 4, 1, 0, 1, 3, 0, 0, 0,  9, 0x21, 0x10, 1, 0, 1, 0x22, 65, 0,  7, 5, 0x82, 3, 4, 0, 10
};

void fake_report(const uint8_t *r) { memcpy(report, r, 8); have_report = 1; }

int libusb_init(void **ctx) { *ctx = &fake_open; return 0; }
ssize_t libusb_get_device_list(void *ctx, void ***list) {
	(void)ctx;
	*list = calloc(2, sizeof(void *));
	if (fake_gone) return 0;
	(*list)[0] = &fake_claimed;
	return 1;
}
void libusb_free_device_list(void **list, int unref) { (void)unref; free(list); }
int libusb_get_device_descriptor(void *dev, void *desc) { (void)dev; memcpy(desc, dev_desc, 18); return 0; }
uint8_t libusb_get_bus_number(void *dev) { (void)dev; return 3; }
uint8_t libusb_get_device_address(void *dev) { (void)dev; return 7; }
int libusb_get_device_speed(void *dev) { (void)dev; return 1; }
int libusb_open(void *dev, void **h) { (void)dev; if (fake_open_error) return fake_open_error; *h = &fake_open; fake_open++; return 0; }
void libusb_close(void *h) { (void)h; fake_open--; }
int libusb_get_configuration(void *h, int *c) { (void)h; *c = 1; return 0; }
int libusb_set_configuration(void *h, int c) { (void)h; (void)c; return -6; }
int libusb_set_auto_detach_kernel_driver(void *h, int e) { (void)h; (void)e; return 0; }
int libusb_claim_interface(void *h, int i) { (void)h; fake_claimed |= 1 << i; return 0; }
int libusb_release_interface(void *h, int i) { (void)h; fake_claimed &= ~(1 << i); return 0; }
int libusb_set_interface_alt_setting(void *h, int i, int a) { (void)h; (void)i; (void)a; return 0; }
int libusb_clear_halt(void *h, unsigned char e) { (void)h; (void)e; return 0; }

static int control(const uint8_t *s, uint8_t *data) {
	int len = s[6] | (s[7] << 8);
	const uint8_t *src = NULL;
	int n = 0;
	if (s[0] == 0x80 && s[1] == 6 && s[3] == 1) { src = dev_desc; n = 18; }
	else if (s[0] == 0x80 && s[1] == 6 && s[3] == 2) { src = cfg_desc; n = 59; }
	else if (s[0] == 0x21 && s[1] == 9) { fake_led = data[0]; fake_set_reports++; return len; }
	else if (s[0] == 0x21) return 0;
	else return -1;
	if (n > len) n = len;
	memcpy(data, src, n);
	return n;
}
int libusb_control_transfer(void *h, uint8_t t, uint8_t r, uint16_t v, uint16_t i, unsigned char *d, uint16_t l, unsigned int to) {
	uint8_t s[8] = { t, r, v, v >> 8, i, i >> 8, l, l >> 8 };
	(void)h; (void)to;
	return control(s, d);
}
transfer *libusb_alloc_transfer(int iso) { (void)iso; return calloc(1, sizeof(transfer)); }
int libusb_submit_transfer(transfer *t) {
	int i;
	if (fake_gone) return -4;
	for (i = 0; i < 4; i++) if (!active[i]) { active[i] = t; countdown[i] = 5; return 0; }
	abort();
}
int libusb_cancel_transfer(transfer *t) {
	int i;
	for (i = 0; i < 4; i++) if (active[i] == t) { countdown[i] = -1; return 0; }
	return -5;
}
int libusb_handle_events_timeout(void *ctx, struct timeval *tv) {
	int i;
	(void)ctx; (void)tv;
	for (i = 0; i < 4; i++) {
		transfer *t = active[i];
		int n;
		if (!t) continue;
		if (fake_gone) { t->status = 5; t->actual_length = 0; }
		else if (countdown[i] < 0) { t->status = 3; t->actual_length = 0; }
		else if (countdown[i] > 0) { countdown[i]--; continue; }
		else if (t->type == 0) {
			n = control(t->buffer, t->buffer + 8);
			t->status = n < 0 ? 4 : 0;
			t->actual_length = n < 0 ? 0 : n;
		} else if (t->endpoint == 0x81 && have_report) {
			memcpy(t->buffer, report, 8);
			t->status = 0; t->actual_length = 8; have_report = 0;
		} else continue;
		active[i] = NULL;
		t->callback(t);
	}
	(void)stall_next;
	return 0;
}
const char *libusb_error_name(int e) { return e == -3 ? "LIBUSB_ERROR_ACCESS" : "LIBUSB_ERROR"; }
