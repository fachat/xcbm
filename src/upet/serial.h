#ifndef UPET_SERIAL_H
#define UPET_SERIAL_H

void upet_serial_configure(int uart1, int uart2);
int upet_serial_init(BUS *bus);
unsigned char upet_serial_read(unsigned int port, unsigned int reg);
unsigned char upet_serial_peek(unsigned int port, unsigned int reg);
void upet_serial_write(unsigned int port, unsigned int reg, unsigned char value);

#endif
