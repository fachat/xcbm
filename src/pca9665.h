
#ifndef PCA9665_H
#define PCA9665_H

/*
 * PCA9665 parallel bus to I2C bus controller, master mode only
 *
 * Follows the FPGA implementation (fpga/cbmio/petio/pca9665_master.vhd). The
 * I2C bus is not emulated bit by bit, but by whole bytes and START/STOP
 * conditions. These take the time that they need on the real bus.
 */

#include "types.h"

/* the I2C bus as seen by the master. All functions are called with the time
   when the condition or byte is complete */
typedef struct i2c_bus_s {
	/* START or repeated START, and address byte (with R/W in bit 0); returns
	   non-zero when a device sent an ACK */
	int	(*address)(void *opaque, unsigned char addr_rw);
	/* data byte to the device(s); returns non-zero for ACK */
	int	(*write)(void *opaque, unsigned char val);
	/* data byte from the device(s); ack is what the master sends after it */
	unsigned char (*read)(void *opaque, int ack);
	/* STOP condition */
	void	(*stop)(void *opaque);
	void	*opaque;
} i2c_bus_t;

#define	PCA9665_BUFLEN	68

typedef struct pca9665_s {
	const i2c_bus_t	*bus;
	void		(*irq)(void *opaque, int asserted);
	void		*opaque;

	// registers
	unsigned char	control, status, data;
	unsigned char	count, own, scll, sclh, timeout, mode;
	unsigned char	indptr;
	unsigned char	soft_first;	// first byte of the software reset sequence was written
	unsigned char	buffer[PCA9665_BUFLEN];
	int		pointer;	// CPU position in the buffer

	// state of the transfer
	int		state;
	int		master_active;	// between START and STOP
	int		address_byte;	// next byte is the address
	int		receiving;
	int		read_direction;	// R/W bit of the last address
	int		index, total;	// position in / length of the transfer
	unsigned char	shift;
	unsigned char	resume_status;	// status before the "invalid count" status

	CLOCK		ready;		// when the oscillator has started
	CLOCK		due;		// end of the current operation, or CLOCK_MAX
} pca9665_t;

/* irq may be NULL */
void pca9665_init(pca9665_t *pca, const i2c_bus_t *bus,
	void (*irq)(void *, int), void *opaque);

/* hardware reset */
void pca9665_reset(pca9665_t *pca);

/* reg is 0-3; now is the time in us */
unsigned char pca9665_read(pca9665_t *pca, unsigned int reg, CLOCK now);
unsigned char pca9665_peek(const pca9665_t *pca, unsigned int reg);
void pca9665_write(pca9665_t *pca, unsigned int reg, unsigned char val, CLOCK now);

/* complete all operations that end at or before now; the next one ends at
   pca->due. Also called by the read and write functions */
void pca9665_service(pca9665_t *pca, CLOCK now);

#endif

