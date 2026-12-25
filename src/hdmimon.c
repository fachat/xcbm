
/*
 * Generic HDMI monitor: the EDID data as read through the DDC (I2C) bus
 *
 * It behaves like a 24C02 EEPROM at address $50: the first byte written is the
 * word address, which is incremented with each byte read and wraps after 256
 * bytes. It is write protected. There are only two EDID blocks, so there is no
 * segment pointer (address $30).
 */

#include <string.h>

#include "types.h"
#include "i2cdev.h"

#define	EDID_ADDR	0x50

typedef struct {
	int	clock;			// pixel clock in 10 kHz
	int	hact, hfront, hsync, hblank;
	int	vact, vfront, vsync, vblank;
	int	hpos, vpos;		// sync polarities, 1 = positive
	int	width, height;		// picture size in mm
} timing_t;

#define	WIDTH_MM	520
#define	HEIGHT_MM	290

static const timing_t t_1080p60 = { 14850, 1920, 88, 44, 280, 1080, 4, 5, 45, 1, 1, WIDTH_MM, HEIGHT_MM };
static const timing_t t_720p60 = { 7425, 1280, 110, 40, 370, 720, 5, 5, 30, 1, 1, WIDTH_MM, HEIGHT_MM };
static const timing_t t_720p50 = { 7425, 1280, 440, 40, 700, 720, 5, 5, 30, 1, 1, WIDTH_MM, HEIGHT_MM };
static const timing_t t_576p50 = { 2700, 720, 12, 64, 144, 576, 5, 5, 49, 0, 0, WIDTH_MM, HEIGHT_MM };
static const timing_t t_480p60 = { 2700, 720, 16, 62, 138, 480, 9, 6, 45, 0, 0, WIDTH_MM, HEIGHT_MM };

/* first 54 bytes of the base block: up to the detailed timings */
static const unsigned char base[54] = {
	0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,	// header
	0x15, 0xb5,		// manufacturer "EMU"
	0x01, 0x00,		// product code
	0x01, 0x00, 0x00, 0x00,	// serial number
	1, 36,			// week 1, 2026
	1, 3,			// EDID 1.3
	0x80,			// digital input
	WIDTH_MM / 10, HEIGHT_MM / 10,
	120,			// gamma 2.2
	0x0e,			// RGB, sRGB colours, first detailed timing is the preferred one
	0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54,	// sRGB colours
	0x21, 0x08, 0x00,	// 640x480@60, 800x600@60, 1024x768@60
	0x81, 0x80,		// 1280x1024@60
	0x81, 0xc0,		// 1280x720@60
	0xd1, 0xc0,		// 1920x1080@60
	0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,	// unused
};

static const char monitor_name[] = "GENERIC HDMI\n";	// 13 characters

static const unsigned char range_limits[18] = {
	0x00, 0x00, 0x00, 0xfd, 0x00,
	49, 76,			// vertical, Hz
	30, 81,			// horizontal, kHz
	15,			// max. pixel clock, 10 MHz
	0x00, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20
};

/* CEA-861 extension: header and data blocks */
static const unsigned char cea[] = {
	0x02, 0x03, 0x00, 0xc1,	// revision 3; offset of the timings set below; underscan,
				// basic audio, one native detailed timing
	// video data block
	0x40 + 9,
	16,			// 1920x1080@60
	31,			// 1920x1080@50
	4,			// 1280x720@60
	19,			// 1280x720@50
	17, 18,			// 720x576@50 4:3, 16:9
	2, 3,			// 720x480@60 4:3, 16:9
	1,			// 640x480@60
	// audio data block: LPCM, 2 channels, 32/44.1/48 kHz, 16 bit
	0x20 + 3, 0x09, 0x07, 0x01,
	// speaker allocation: front left / right
	0x80 + 3, 0x01, 0x00, 0x00,
	// HDMI vendor specific data block, physical address 1.0.0.0
	0x60 + 5, 0x03, 0x0c, 0x00, 0x10, 0x00,
	// video capability data block: RGB range selectable, underscan
	0xe0 + 2, 0x00, 0x4a,
};

/* detailed timing descriptor, 18 bytes */
static unsigned char *add_timing(unsigned char *p, const timing_t *t) {
	p[0] = t->clock & 0xff;
	p[1] = t->clock >> 8;
	p[2] = t->hact & 0xff;
	p[3] = t->hblank & 0xff;
	p[4] = ((t->hact >> 8) << 4) | (t->hblank >> 8);
	p[5] = t->vact & 0xff;
	p[6] = t->vblank & 0xff;
	p[7] = ((t->vact >> 8) << 4) | (t->vblank >> 8);
	p[8] = t->hfront & 0xff;
	p[9] = t->hsync & 0xff;
	p[10] = ((t->vfront & 15) << 4) | (t->vsync & 15);
	p[11] = ((t->hfront >> 8) << 6) | ((t->hsync >> 8) << 4)
		| ((t->vfront >> 4) << 2) | (t->vsync >> 4);
	p[12] = t->width & 0xff;
	p[13] = t->height & 0xff;
	p[14] = ((t->width >> 8) << 4) | (t->height >> 8);
	p[15] = 0;
	p[16] = 0;
	p[17] = 0x18 | (t->vpos << 2) | (t->hpos << 1);
	return p + 18;
}

static void set_checksum(unsigned char *block) {
	unsigned char sum = 0;
	for (int i = 0; i < 127; i++) {
		sum += block[i];
	}
	block[127] = -sum;
}

static void build_edid(unsigned char *edid) {
	unsigned char *p;

	memset(edid, 0, EDID_LEN);

	memcpy(edid, base, sizeof(base));
	p = add_timing(edid + sizeof(base), &t_1080p60);
	p = add_timing(p, &t_576p50);
	p[3] = 0xfc;
	memcpy(p + 5, monitor_name, 13);
	memcpy(p + 18, range_limits, sizeof(range_limits));
	edid[126] = 1;			// number of extensions
	set_checksum(edid);

	p = edid + 128;
	memcpy(p, cea, sizeof(cea));
	p[2] = sizeof(cea);
	p = add_timing(p + sizeof(cea), &t_480p60);
	p = add_timing(p, &t_720p60);
	add_timing(p, &t_720p50);
	set_checksum(edid + 128);
}

static int mon_start(i2cdev_t *dev, int read) {
	hdmimon_t *mon = (hdmimon_t*) dev;
	mon->first = !read;
	return 1;
}

static int mon_write(i2cdev_t *dev, unsigned char val) {
	hdmimon_t *mon = (hdmimon_t*) dev;
	if (!mon->first) {
		return 0;	// write protected
	}
	mon->pointer = val;
	mon->first = 0;
	return 1;
}

static unsigned char mon_read(i2cdev_t *dev) {
	hdmimon_t *mon = (hdmimon_t*) dev;
	return mon->edid[mon->pointer++];
}

void hdmimon_init(hdmimon_t *mon) {
	memset(mon, 0, sizeof(*mon));
	mon->dev.name = "HDMI monitor";
	mon->dev.addr = EDID_ADDR;
	mon->dev.start = mon_start;
	mon->dev.write = mon_write;
	mon->dev.read = mon_read;
	build_edid(mon->edid);
}

