#ifndef UPET_MAX3421E_H
#define UPET_MAX3421E_H

#include <stdint.h>

/* is the chip on the board? (default yes) */
void max3421e_set_fitted(int flag);
int max3421e_is_fitted(void);

/* power-on. irq is called with the state of the INT output (1 = active) */
void max3421e_init(alarm_context_t *actx, void (*irq)(int active));

/* SPI interface */
void max3421e_select(int select);
uint8_t max3421e_handle(uint8_t value);

#endif
