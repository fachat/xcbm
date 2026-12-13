#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "uart16550.h"
#include "serial.h"

#define SERIAL_POLL_CYCLES 100

typedef struct {
	uart16550_t uart;
	alarm_t alarm;
	int enabled, master, slave;
	scnt irq_mask;
	CLOCK rx_due;
} serial_port_t;

static serial_port_t ports[2] = {
	{ .master = -1, .slave = -1, .irq_mask = 0x10 },
	{ .master = -1, .slave = -1, .irq_mask = 0x20 }
};

int upet_hardware_option(const char *list) {
	const char *p = list;
	int enabled[2] = { ports[0].enabled, ports[1].enabled };
	do {
		const char *end = strchr(p, ',');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		int on = 1, index;
		if (len && (*p == '+' || *p == '-')) {
			on = *p != '-';
			p++;
			len--;
		}
		if (len == 5 && !strncmp(p, "UART1", len)) index = 0;
		else if (len == 5 && !strncmp(p, "UART2", len)) index = 1;
		else {
			fprintf(stderr, "Unknown hardware simulation: '%.*s'\n", (int)len, p);
			return -1;
		}
		enabled[index] = on;
		if (!end) break;
		p = end + 1;
	} while (1);
	ports[0].enabled = enabled[0];
	ports[1].enabled = enabled[1];
	return 0;
}

static void serial_close(void) {
	int i;
	for (i = 0; i < 2; i++) {
		if (ports[i].master >= 0) close(ports[i].master);
		if (ports[i].slave >= 0) close(ports[i].slave);
		ports[i].master = ports[i].slave = -1;
	}
}

static void serial_irq(void *opaque, int asserted) {
	serial_port_t *port = opaque;
	cpu_set_irq(port->irq_mask, asserted);
}

static int serial_transmit(void *opaque, unsigned char value) {
	serial_port_t *port = opaque;
	ssize_t n = write(port->master, &value, 1);
	if (n == 1) return 1;
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
	if (n == 0) errno = EIO;
	perror("UART pseudo-terminal write");
	exit(EXIT_FAILURE);
}

static void serial_poll(alarm_t *alarm, CLOCK now) {
	serial_port_t *port = alarm->data;
	unsigned char value;
	ssize_t n;
	uart16550_service(&port->uart, now);
	if (!(port->uart.mcr & 0x10) && now >= port->rx_due) {
		n = read(port->master, &value, 1);
		if (n == 1) {
			uart16550_receive(&port->uart, value, now);
			port->rx_due = now + uart16550_character_time(&port->uart);
		} else if (n < 0 && errno != EAGAIN && errno != EINTR) {
			perror("UART pseudo-terminal read");
			exit(EXIT_FAILURE);
		}
	}
	set_alarm_clock(alarm, now + SERIAL_POLL_CYCLES);
}

int upet_serial_init(BUS *bus) {
	int i;
	if (atexit(serial_close)) {
		fprintf(stderr, "Cannot register UART cleanup\n");
		return -1;
	}
	for (i = 0; i < 2; i++) {
		serial_port_t *port = &ports[i];
		struct termios term;
		char *path;
		if (!port->enabled) continue;
		port->master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
		if (port->master < 0 || grantpt(port->master) || unlockpt(port->master) ||
		    !(path = ptsname(port->master)) ||
		    (port->slave = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0 ||
		    tcgetattr(port->slave, &term)) {
			perror("Cannot create UART pseudo-terminal");
			serial_close();
			return -1;
		}
		cfmakeraw(&term);
		if (tcsetattr(port->slave, TCSANOW, &term)) {
			perror("Cannot configure UART pseudo-terminal");
			serial_close();
			return -1;
		}
		fprintf(stderr, "UART%d: %s\n", i + 1, path);
		logout(0, "UART%d pseudo-terminal: %s", i + 1, path);
		uart16550_init(&port->uart, serial_irq, serial_transmit, port);
		alarm_init(&port->alarm, i ? "UART2" : "UART1",
			&bus->actx, serial_poll, port);
		set_alarm_clock_diff(&port->alarm, SERIAL_POLL_CYCLES);
	}
	return 0;
}

unsigned char upet_serial_read(unsigned int port, unsigned int reg) {
	serial_port_t *p = &ports[port];
	return p->enabled ? uart16550_read(&p->uart, reg, p->alarm.context->clk) : 0;
}

unsigned char upet_serial_peek(unsigned int port, unsigned int reg) {
	serial_port_t *p = &ports[port];
	return p->enabled ? uart16550_peek(&p->uart, reg, p->alarm.context->clk) : 0;
}

void upet_serial_write(unsigned int port, unsigned int reg, unsigned char value) {
	serial_port_t *p = &ports[port];
	if (p->enabled) uart16550_write(&p->uart, reg, value, p->alarm.context->clk);
}
