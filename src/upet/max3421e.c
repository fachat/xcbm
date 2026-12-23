/*
 * MAX3421E USB host controller, at SPI device 2 of the Micro-PET.
 *
 * Emulates the host mode of the chip on register level, see the "MAX3421E
 * Programming Guide". The devices are in usbdev.c and the other usb*.c files.
 *
 * The state is updated when the chip is accessed, from the 1 MHz clock.
 * An alarm is only used if the INT output is enabled, or if a real USB
 * device needs to be served.
 *
 * Not emulated: peripheral mode, isochronous transfers, suspend/resume,
 * and the edge mode of the INT output (INTLEVEL=0).
 */

#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "max3421e.h"
#include "usbdev.h"

/* registers */
enum {
	rRCVFIFO = 1, rSNDFIFO = 2, rSUDFIFO = 4, rRCVBC = 6, rSNDBC = 7,
	rUSBIRQ = 13, rUSBIEN, rUSBCTL, rCPUCTL, rPINCTL, rREVISION,
	rIOPINS1 = 20, rIOPINS2, rGPINIRQ, rGPINIEN, rGPINPOL,
	rHIRQ = 25, rHIEN, rMODE, rPERADDR, rHCTL, rHXFR, rHRSL
};

#define	REVISION	0x13

/* USBIRQ, USBCTL, CPUCTL, PINCTL */
#define	OSCOKIRQ	0x01
#define	CHIPRES		0x20
#define	PWRDOWN		0x10
#define	IE		0x01
#define	FDUPSPI		0x10
#define	INTLEVEL	0x08

/* HIRQ */
#define	HXFRDNIRQ	0x80
#define	FRAMEIRQ	0x40
#define	CONDETIRQ	0x20
#define	SNDBAVIRQ	0x08
#define	RCVDAVIRQ	0x04
#define	BUSEVENTIRQ	0x01

/* MODE */
#define	SOFKAENAB	0x08
#define	HUBPRE		0x04
#define	LOWSPEED	0x02
#define	HOST		0x01

/* HCTL */
#define	SNDTOG1		0x80
#define	SNDTOG0		0x40
#define	RCVTOG1		0x20
#define	RCVTOG0		0x10
#define	SAMPLEBUS	0x04
#define	BUSRST		0x01

/* HRSL */
#define	JSTATUS		0x80
#define	KSTATUS		0x40
#define	SNDTOGRD	0x20
#define	RCVTOGRD	0x10
enum {
	hrSUCCESS = 0, hrBUSY = 1, hrBADREQ = 2, hrNAK = 4, hrSTALL = 5,
	hrTOGERR = 6, hrBADBC = 8, hrTIMEOUT = 14
};

/* times in us */
#define	T_OSC		1000		/* oscillator start */
#define	T_BUSRST	50000		/* USB reset */
#define	T_FRAME		1000
#define	T_RETRY		100		/* check for a pending transfer */
#define	T_SERVICE	10000

#define	FIFO		64

static int fitted = 1;

static alarm_context_t *actx;
static alarm_t alarm;
static void (*int_out)(int active);
static int int_state;

/* registers, unless they are handled separately below */
static uint8_t regs[32];

static uint8_t hirq, usbirq;
static int jk;				/* sampled bus state */
static int sndtog, rcvtog;
static int hrslt;
static int line;			/* last seen speed of the attached device, -1 = none */

/* times of the next events, CLOCK_MAX = none */
static CLOCK t_osc, t_busrst, t_frame, t_xfer;
static int xfer_phase;			/* 1 = token sent, 2 = result known */
static int xfer_result;
static uint8_t xfer_req;

/* double buffered FIFOs */
static uint8_t snd[2][FIFO];
static int snd_len[2], snd_armed[2];
static int snd_cpu, snd_sie, snd_ptr;
static uint8_t rcv[2][FIFO];
static int rcv_len[2];
static int rcv_num, rcv_ptr;		/* rcv[0] is the one the CPU sees */
static uint8_t sud[8];
static int sud_ptr;

/* received packet of the current transfer, until it is done */
static uint8_t in_data[FIFO];
static int in_len;

/* SPI */
static int selected, spi_state, spi_reg, spi_write;

/* ------------------------------------------------------------------- */

void max3421e_set_fitted(int flag) {
	fitted = flag;
}

int max3421e_is_fitted(void) {
	return fitted;
}

static CLOCK now(void) {
	return actx ? actx->clk : 0;
}

/* chip reset: some of the pin configuration survives */
static void chip_reset(void) {
	uint8_t pinctl = regs[rPINCTL], io1 = regs[rIOPINS1], io2 = regs[rIOPINS2];
	uint8_t usbctl = regs[rUSBCTL], pol = regs[rGPINPOL];

	memset(regs, 0, sizeof(regs));
	regs[rPINCTL] = pinctl;
	regs[rIOPINS1] = io1;
	regs[rIOPINS2] = io2;
	regs[rUSBCTL] = usbctl;
	regs[rGPINPOL] = pol;

	usbirq = 0;
	hirq = SNDBAVIRQ;
	jk = 0;
	sndtog = rcvtog = 0;
	hrslt = 0;
	line = -1;
	t_osc = t_busrst = t_frame = t_xfer = CLOCK_MAX;
	xfer_phase = 0;
	memset(snd_armed, 0, sizeof(snd_armed));
	memset(snd_len, 0, sizeof(snd_len));
	snd_cpu = snd_sie = snd_ptr = 0;
	rcv_num = rcv_ptr = 0;
	sud_ptr = 0;
}

/* ------------------------------------------------------------------- */

/* sample the bus: J is the idle state for the speed selected with LOWSPEED */
static void sample_bus(void) {
	int speed = usb_root_speed();
	if (speed < 0) {
		jk = 0;
	} else {
		int host_low = (regs[rMODE] & LOWSPEED) != 0;
		jk = (host_low == (speed == USB_LOW)) ? JSTATUS : KSTATUS;
	}
}

/* time on the bus for a number of bytes in us */
static int bus_time(int bytes) {
	int low = regs[rMODE] & (LOWSPEED | HUBPRE);
	return low ? 1 + bytes * 16 / 3 : 1 + bytes * 2 / 3;
}

/* the device for the current transfer, or NULL if none would answer */
static usbdev_t *xfer_device(void) {
	int behind_hub;
	usbdev_t *dev = usb_route(regs[rPERADDR] & 0x7f, &behind_hub);
	int root = usb_root_speed();

	(void)behind_hub;
	if (!dev) return NULL;
	/* The chip has to talk in the right speed: LOWSPEED for all low speed
	   devices, and also HUBPRE if the device is behind a (full speed) hub.
	   See max3421_set_speed() in the Linux driver for all combinations */
	if (((regs[rMODE] & LOWSPEED) != 0) != (dev->speed == USB_LOW)) return NULL;
	if (((regs[rMODE] & HUBPRE) != 0) != (root == USB_FULL && dev->speed == USB_LOW)) return NULL;
	return dev;
}

/* run the transaction. returns the HRSLT code, or -1 if it is not finished */
static int run_xfer(void) {
	int ep = xfer_req & 0x0f;
	int toggle = 0, rv;
	usbdev_t *dev = xfer_device();

	in_len = -1;
	if (!dev) return hrTIMEOUT;

	switch (xfer_req & 0xf0) {
	case 0x10:	/* SETUP */
		rv = usbdev_token(dev, USB_PID_SETUP, 0, sud, 8, &toggle);
		break;
	case 0x00:	/* IN */
		if (rcv_num == 2) return hrNAK;		/* no buffer free */
		rv = usbdev_token(dev, USB_PID_IN, ep, in_data, FIFO, &toggle);
		if (rv >= 0) {
			/* the packet is acknowledged, but ignored on a wrong toggle */
			if (toggle != rcvtog) return hrTOGERR;
			rcvtog ^= 1;
			in_len = rv;
		}
		break;
	case 0x20:	/* OUT */
		toggle = sndtog;
		rv = usbdev_token(dev, USB_PID_OUT, ep, snd[snd_sie],
			snd_armed[snd_sie] ? snd_len[snd_sie] : 0, &toggle);
		if (rv >= 0) {
			sndtog ^= 1;
			if (snd_armed[snd_sie]) {
				snd_armed[snd_sie] = 0;
				snd_sie ^= 1;
			}
			hirq |= SNDBAVIRQ;
		}
		break;
	case 0x80:	/* HS-IN */
		rv = usbdev_token(dev, USB_PID_HSIN, ep, in_data, FIFO, &toggle);
		break;
	case 0xa0:	/* HS-OUT */
		rv = usbdev_token(dev, USB_PID_HSOUT, ep, NULL, 0, &toggle);
		break;
	default:
		return hrBADREQ;
	}

	switch (rv) {
	case USB_PENDING: return -1;
	case USB_NAK: return hrNAK;
	case USB_STALL: return hrSTALL;
	case USB_GONE: return hrTIMEOUT;
	}
	return hrSUCCESS;
}

static void service_xfer(CLOCK t) {
	while (t >= t_xfer) {
		if (xfer_phase == 1) {
			int rv = run_xfer();
			if (rv < 0) {
				/* a real device is still busy with it */
				t_xfer = t + T_RETRY;
				return;
			}
			xfer_result = rv;
			xfer_phase = 2;
			/* handshake, and data of an IN (that of an OUT is
			   included in the time before) */
			t_xfer += bus_time(2 + (in_len > 0 ? in_len : 0));
		} else {
			if (in_len >= 0) {
				memcpy(rcv[rcv_num], in_data, in_len);
				rcv_len[rcv_num++] = in_len;
				hirq |= RCVDAVIRQ;
			}
			hrslt = xfer_result;
			hirq |= HXFRDNIRQ;
			xfer_phase = 0;
			t_xfer = CLOCK_MAX;
		}
	}
}

static void start_xfer(uint8_t req) {
	int bytes = 5;
	if (!(regs[rMODE] & HOST) || (regs[rUSBCTL] & CHIPRES)) return;
	if (xfer_phase) return;		/* still busy */
	xfer_req = req;
	if ((req & 0xf0) == 0x10) bytes += 11;
	else if ((req & 0xf0) == 0x20) bytes += 3 + (snd_armed[snd_sie] ? snd_len[snd_sie] : 0);
	hrslt = hrBUSY;
	xfer_phase = 1;
	t_xfer = now() + bus_time(bytes);
}

/* bring the state up to date */
static void service(void) {
	CLOCK t = now();
	int speed;

	usb_clock = t;

	if (t >= t_osc) {
		t_osc = CLOCK_MAX;
		usbirq |= OSCOKIRQ;
	}
	if (!(regs[rMODE] & HOST)) return;

	speed = usb_root_speed();
	if (speed != line) {
		logout(0, "MAX3421E: %s", speed < 0 ? "device disconnected" :
			speed == USB_LOW ? "low speed device connected" : "full speed device connected");
		line = speed;
		sample_bus();
		hirq |= CONDETIRQ;
	}
	if (t >= t_busrst) {
		t_busrst = CLOCK_MAX;
		usb_bus_reset();
		hirq |= BUSEVENTIRQ;
	}
	if (t >= t_frame) {
		t_frame += ((t - t_frame) / T_FRAME + 1) * T_FRAME;
		hirq |= FRAMEIRQ;
	}
	service_xfer(t);
}

static void update_int(void) {
	int active = (regs[rCPUCTL] & IE) && (regs[rPINCTL] & INTLEVEL) &&
		((hirq & regs[rHIEN]) || (usbirq & regs[rUSBIEN]));
	if (active != int_state) {
		int_state = active;
		if (int_out) int_out(active);
	}
}

/* set the alarm for the next event, if somebody needs to know about it */
static void update_alarm(CLOCK t) {
	CLOCK next = CLOCK_MAX;

	if (!alarm.context) return;
	if (regs[rCPUCTL] & IE) {
		next = t + T_FRAME;	/* also for a (dis)connect */
		if (t_osc < next) next = t_osc;
		if (t_busrst < next) next = t_busrst;
		if (t_frame < next) next = t_frame;
		if (t_xfer < next) next = t_xfer;
		if (next <= t) next = t + 1;
	}
	if (usb_service() && next > t + T_SERVICE) next = t + T_SERVICE;
	if (alarm.clk != next) set_alarm_clock(&alarm, next);
}

static void alarm_cb(alarm_t *a, CLOCK t) {
	(void)a;
	service();
	update_int();
	update_alarm(t);
}

/* ------------------------------------------------------------------- */

static uint8_t reg_read(int reg) {
	uint8_t rv = 0;
	switch (reg) {
	case rRCVFIFO:
		if (rcv_num && rcv_ptr < FIFO) rv = rcv[0][rcv_ptr++];
		return rv;
	case rRCVBC:
		return rcv_num ? rcv_len[0] : 0;
	case rUSBIRQ:
		return usbirq;
	case rREVISION:
		return REVISION;
	case rHIRQ:
		return hirq;
	case rHCTL:
		return (t_busrst != CLOCK_MAX) ? BUSRST : 0;
	case rHRSL:
		return jk | (sndtog ? SNDTOGRD : 0) | (rcvtog ? RCVTOGRD : 0) | hrslt;
	case rSNDFIFO: case rSUDFIFO: case rHXFR:
		return 0;
	}
	return regs[reg];
}

static void write_sndbc(int len) {
	int other = snd_cpu ^ 1;
	if (len > FIFO) len = FIFO;
	if (len == 0 && snd_ptr == 0 && snd_armed[other]) {
		/* take back a buffer that has not been sent, e.g. due to a NAK.
		   The data in it stays, but the first byte has to be written
		   again (see "MAX3421E Revisions 1 and 2 Host OUT Transfers") */
		snd_armed[other] = 0;
		snd_cpu = snd_sie = other;
		return;
	}
	snd_len[snd_cpu] = len;
	snd_armed[snd_cpu] = 1;
	snd_ptr = 0;
	snd_cpu = other;
	if (snd_armed[snd_cpu]) hirq &= ~SNDBAVIRQ;
	else hirq |= SNDBAVIRQ;
}

static void reg_write(int reg, uint8_t val) {
	/* in reset, only the USBCTL and PINCTL registers can be used */
	if ((regs[rUSBCTL] & CHIPRES) && reg != rUSBCTL && reg != rPINCTL) return;

	switch (reg) {
	case rSNDFIFO:
		if (snd_ptr < FIFO) snd[snd_cpu][snd_ptr++] = val;
		break;
	case rSUDFIFO:
		sud[sud_ptr] = val;
		sud_ptr = (sud_ptr + 1) & 7;
		break;
	case rSNDBC:
		write_sndbc(val & 0x7f);
		break;
	case rUSBIRQ:
		usbirq &= ~val;
		break;
	case rUSBCTL: {
		int old = regs[rUSBCTL];
		regs[rUSBCTL] = val & (CHIPRES | PWRDOWN);
		if (val & CHIPRES) {
			chip_reset();
		} else if (old & CHIPRES) {
			t_osc = now() + T_OSC;
		}
		break;
	}
	case rPINCTL:
		if (!(val & INTLEVEL) && (regs[rCPUCTL] & IE))
			logout(1, "MAX3421E: the edge mode of the INT output is not emulated");
		regs[reg] = val & 0x1f;
		break;
	case rIOPINS1: case rIOPINS2:
		/* inputs in the upper half are tied to GND */
		regs[reg] = val & 0x0f;
		break;
	case rHIRQ:
		hirq &= ~(val & ~RCVDAVIRQ);
		if ((val & RCVDAVIRQ) && rcv_num) {
			/* next buffer */
			memcpy(rcv[0], rcv[1], FIFO);
			rcv_len[0] = rcv_len[1];
			rcv_ptr = 0;
			if (--rcv_num == 0) hirq &= ~RCVDAVIRQ;
		}
		break;
	case rMODE: {
		int old = regs[rMODE];
		regs[rMODE] = val;
		if (!(val & HOST)) {
			t_busrst = t_frame = t_xfer = CLOCK_MAX;
			xfer_phase = 0;
			line = -1;
			break;
		}
		if (!(val & SOFKAENAB)) {
			t_frame = CLOCK_MAX;
		} else if (!(old & SOFKAENAB) || t_frame == CLOCK_MAX) {
			/* the first frame starts 1 ms after setting the bit */
			t_frame = now() + T_FRAME;
		}
		break;
	}
	case rHCTL:
		if ((val & (SNDTOG1 | SNDTOG0)) == SNDTOG1) sndtog = 1;
		if ((val & (SNDTOG1 | SNDTOG0)) == SNDTOG0) sndtog = 0;
		if ((val & (RCVTOG1 | RCVTOG0)) == RCVTOG1) rcvtog = 1;
		if ((val & (RCVTOG1 | RCVTOG0)) == RCVTOG0) rcvtog = 0;
		if (!(regs[rMODE] & HOST)) break;
		if (val & SAMPLEBUS) sample_bus();
		if (val & BUSRST) {
			if (t_busrst == CLOCK_MAX) {
				logout(0, "MAX3421E: USB reset");
				t_busrst = now() + T_BUSRST;
			}
		} else if (t_busrst != CLOCK_MAX && !(val & 0xf4)) {
			/* writing 0 ends the reset early */
			t_busrst = now();
		}
		break;
	case rHXFR:
		start_xfer(val);
		break;
	case rRCVFIFO: case rRCVBC: case rREVISION: case rHRSL:
		break;
	default:
		regs[reg] = val;
	}
}

/* ------------------------------------------------------------------- */

void max3421e_select(int select) {
	if (select && !selected) {
		spi_state = 0;
	}
	selected = select;
}

uint8_t max3421e_handle(uint8_t value) {
	uint8_t rv = 0;

	/* without the chip, there is always 0 on the bus - this makes sure the
	   driver does not see an "oscillator ok" from an old transfer */
	if (!fitted || !selected) return 0;

	service();

	if (spi_state == 0) {
		/* command byte: register, direction. Returns the status bits */
		spi_reg = value >> 3;
		spi_write = value & 0x02;
		spi_state = 1;
		if (spi_reg == rSUDFIFO) sud_ptr = 0;
		rv = hirq;
	} else {
		if (spi_write) reg_write(spi_reg, value);
		else rv = reg_read(spi_reg);
		/* the register number increases from R13 up to R20 */
		if (spi_reg >= 13 && spi_reg < 20) spi_reg++;
	}
	service();
	update_int();
	update_alarm(now());

	/* in half duplex mode, MISO is not driven */
	return (regs[rPINCTL] & FDUPSPI) ? rv : 0;
}

void max3421e_init(alarm_context_t *ctx, void (*irq)(int active)) {
	actx = ctx;
	int_out = irq;
	int_state = 0;
	selected = spi_state = 0;
	memset(regs, 0, sizeof(regs));
	chip_reset();
	t_osc = now() + T_OSC;
	if (ctx && !alarm.context)
		alarm_init(&alarm, "MAX3421E", ctx, alarm_cb, 0, NULL);
	if (fitted) update_alarm(now());
}
