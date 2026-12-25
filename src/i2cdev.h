
#ifndef I2CDEV_H
#define I2CDEV_H

/*
 * I2C devices, and up to 8 I2C busses behind a TCA9548A I2C switch
 */

#include "types.h"
#include "pca9665.h"

#define	I2C_NUM_BUS	8
#define	I2C_MAX_DEVS	16

typedef struct i2cdev_s {
	const char	*name;
	unsigned char	addr;		// 7 bit I2C address
	/* the device has been addressed; returns non-zero for ACK */
	int		(*start)(struct i2cdev_s *dev, int read);
	/* byte from the master; returns non-zero for ACK */
	int		(*write)(struct i2cdev_s *dev, unsigned char val);
	/* byte to the master */
	unsigned char	(*read)(struct i2cdev_s *dev);
} i2cdev_t;

typedef struct {
	i2cdev_t	*devs[I2C_MAX_DEVS];
	int		bus[I2C_MAX_DEVS];	// bus number of the device
	int		selected[I2C_MAX_DEVS];	// has sent an ACK for its address
	int		num_devs;

	int		has_switch;	// without switch, all devices are on one bus
	unsigned char	sw_addr;	// 7 bit I2C address of the switch
	unsigned char	sw_ctrl;	// control register as written
	unsigned char	sw_active;	// busses connected (after STOP)
	int		sw_selected;

	i2c_bus_t	master;		// upstream side, for the I2C master
} i2cswitch_t;

/* sw_addr is the 7 bit address of the switch, or 0 when there is none */
void i2cswitch_init(i2cswitch_t *sw, unsigned char sw_addr);

/* reset of the switch (/RESET pin): disconnects all busses */
void i2cswitch_reset(i2cswitch_t *sw);

/* attach device to bus 0-7 */
void i2cswitch_attach(i2cswitch_t *sw, int bus, i2cdev_t *dev);

/* --------------------------------------------------------------------- */

/* EDID EEPROM of an HDMI monitor, at the DDC address $50 */

#define	EDID_LEN	256

typedef struct {
	i2cdev_t	dev;		// must be first
	unsigned char	edid[EDID_LEN];
	unsigned char	pointer;	// word address
	int		first;		// next byte written is the word address
} hdmimon_t;

void hdmimon_init(hdmimon_t *mon);

#endif

