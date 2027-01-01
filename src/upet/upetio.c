
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"

#include "timer.h"
#include "video.h"
#include "keys.h"
#include "io.h"

#include "petio.h"
#include "pia.h"
#include "via.h"
#include "parallel.h"
#include "piavia.h"
#include "hal.h"
#include "viccy2.h"

#include "ctrl.h"
#include "spi.h"
#include "serial.h"
#include "i2c.h"



int io_init(BUS *bus) {

	if (piavia_init(bus)) return -1;
	piavia_set_pa_hook(hal_pa);
	i2c_init(bus);
	return upet_serial_init(bus);
}

/*
 * $e808-$e80a is the SPI interface (and $e80b, where it is not the high 32k
 * bank register). $e80c-$e80f is the I2C controller (-H I2C); without it,
 * nothing answers there.
 */
static int is_spi(scnt addr) {
	return (addr & 0x0c) == 0x08 && !ctrl_is_reg(addr);
}

static int is_i2c(scnt addr) {
	return (addr & 0x0c) == 0x0c && i2c_is_fitted();
}

void io_wr(scnt addr, scnt val) {

	logout(0, "io_wr %02x to %04x", val, addr);

	register uchar a = (addr & 0xf0);
	switch(a) {
	case 0x00:
		//logout(0, "io_wr(0) %02x to %04x", val, addr);

		if (ctrl_is_reg(addr)) {
			logout(0, "to ctrl_wr(0) %02x to %04x", val, addr);
			// e800-e807, e80b
			ctrl_wr(addr, val);
		} else if (is_spi(addr)) {
			// e808-e80a (e80b on old FPGA / CPLD)
			spi_wr(addr, val);
		} else if (is_i2c(addr)) {
			// e80c-e80f
			i2c_wr(addr, val);
		}
		break;
	case 0x10:
		if (addr & 0x08) {
			upet_serial_write(0, addr & 7, val);
		} else {
			pia_wr(&pia1, addr, val);
		}
		break;
	case 0x20:
		if (addr & 0x08) {
			upet_serial_write(1, addr & 7, val);
		} else {
			pia_wr(&pia2, addr, val);
		}
		break;
	case 0x30:
		//dac_wr(&dac, addr, val);
		break;
	case 0x40: 
		via_wr(&via, addr, val);
		if ((addr & 15) == VIA_PCR && (val & 0x0c) == 0x0c)
			viccy2_set_charset((val >> 1) & 1);
		break;
	case 0x80:
	case 0x90:
	case 0xa0:
	case 0xb0:
	case 0xc0:
	case 0xd0:
		viccy2_wr(addr, val);
		break;
	default:
		break;
	}
}

scnt io_rd(scnt addr) {


	logout(0, "io_rd from %04x", addr);

	register uchar a = (addr & 0xf0);

	switch(a) {
        case 0x00:
                if (ctrl_is_reg(addr)) {
                        // e800-e807, e80b
                        return ctrl_rd(addr);
                } else if (is_spi(addr)) {
                        // e808-e80a (e80b on old FPGA / CPLD)
                        return spi_rd(addr);
                } else if (is_i2c(addr)) {
                        // e80c-e80f
                        return i2c_rd(addr);
                }
                break;
	case 0x10:
		if (addr & 0x08) {
			return upet_serial_read(0, addr & 7);
		} 
		return pia_rd(&pia1, addr);
	case 0x20:
		if (addr & 0x08) {
			return upet_serial_read(1, addr & 7);
		} 
		return pia_rd(&pia2, addr);
	case 0x40:
		return via_rd(&via, addr);
	case 0x80:
	case 0x90:
	case 0xa0:
	case 0xb0:
	case 0xc0:
	case 0xd0:
		return viccy2_rd(addr);
		break;
	default:
		break;
	}
	return addr >> 8;
}

// note: PET I/O chips do not change state on read
scnt io_peek(scnt addr) {

	logout(0, "io_peek from %04x", addr);

	register uchar a = (addr & 0xf0);
	switch(a) {
	case 0x00:
		if (ctrl_is_reg(addr)) return ctrl_rd(addr);
		if (is_spi(addr)) return spi_peek(addr);
		return is_i2c(addr) ? i2c_peek(addr) : addr >> 8;
	case 0x80:
	case 0x90:
	case 0xa0:
	case 0xb0:
	case 0xc0:
	case 0xd0:
		return viccy2_peek(addr);
	case 0x10:
		if (addr & 0x08) return upet_serial_peek(0, addr & 7);
		return pia_rd(&pia1, addr);
	case 0x20:
		if (addr & 0x08) return upet_serial_peek(1, addr & 7);
		return pia_rd(&pia2, addr);
	case 0x40:
		return io_rd(addr);
	}
	return 0;
}


