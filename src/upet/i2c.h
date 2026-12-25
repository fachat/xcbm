
#ifndef UPET_I2C_H
#define UPET_I2C_H

/*
 * I2C interface at $e80c-$e80f, like in the Ultra-CPU 3.0A
 */

/* fitted: the I2C master is there; has_switch: with the TCA9548A I2C switch at
   $70, otherwise all devices are on a single bus; monitor: a monitor is
   connected to the HDMI port. The default is to have all of them */
void i2c_configure(int fitted, int has_switch, int monitor);

void i2c_init(BUS *bus);

int i2c_is_fitted(void);

/* the lowest two address bits select the register */
void i2c_wr(scnt addr, scnt val);
scnt i2c_rd(scnt addr);
scnt i2c_peek(scnt addr);

/* HDMI hot plug detect, non-zero when a monitor is connected */
int i2c_hpd(void);

/* reset the I2C switch */
void i2c_reset_switch(void);

#endif

