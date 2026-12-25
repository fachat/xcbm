
#include <string.h>

#include "types.h"
#include "pca9665.h"

/* registers */
#define	REG_STATUS	0	/* read */
#define	REG_INDPTR	0	/* write */
#define	REG_DATA	1
#define	REG_INDIRECT	2
#define	REG_CONTROL	3

/* indirect registers */
#define	IND_COUNT	0
#define	IND_OWN		1
#define	IND_SCLL	2
#define	IND_SCLH	3
#define	IND_TIMEOUT	4
#define	IND_RESET	5
#define	IND_MODE	6

/* control register */
#define	CON_AA		0x80
#define	CON_ENSIO	0x40
#define	CON_STA		0x20
#define	CON_STO		0x10
#define	CON_SI		0x08
#define	CON_MODE	0x01	/* buffered mode */

/* states */
#define	ST_IDLE		0	/* not master of the bus */
#define	ST_START	1	/* START or repeated START is being sent */
#define	ST_HELD		2	/* SI is set, waits for the CPU with SCL low */
#define	ST_BYTE		3	/* a byte is being transferred */
#define	ST_STOP		4	/* STOP is being sent */

/* time from setting ENSIO until the first START, in us (10138 clocks of 18 MHz) */
#define	STARTUP_US	563

/* minimum SCL low and high counts for the bus modes (1/28.5 us) */
static const unsigned char min_low[4] = { 157, 44, 17, 14 };
static const unsigned char min_high[4] = { 134, 20, 9, 5 };


static void update_irq(pca9665_t *pca) {
	if (pca->irq) {
		pca->irq(pca->opaque, (pca->control & (CON_ENSIO | CON_SI)) == (CON_ENSIO | CON_SI));
	}
}

static unsigned int limit(unsigned int val, unsigned int min) {
	return val < min ? min : val;
}

/* duration of a number of SCL clock cycles in us, at least 1 */
static unsigned int clocks_us(const pca9665_t *pca, unsigned int n) {
	unsigned int cnt = limit(pca->scll, min_low[pca->mode])
			+ limit(pca->sclh, min_high[pca->mode]);
	return (n * cnt * 2 + 56) / 57;
}

void pca9665_reset(pca9665_t *pca) {
	pca->control = 0;
	pca->status = 0xf8;
	pca->data = 0;
	pca->count = 1;
	pca->own = 0xe0;
	pca->scll = min_low[0];
	pca->sclh = min_high[0];
	pca->timeout = 0xff;
	pca->mode = 0;
	pca->indptr = 0;
	pca->soft_first = 0;
	pca->pointer = 0;
	pca->state = ST_IDLE;
	pca->master_active = 0;
	pca->address_byte = 0;
	pca->receiving = 0;
	pca->read_direction = 0;
	pca->index = 0;
	pca->total = 0;
	pca->resume_status = 0xf8;
	pca->ready = 0;
	pca->due = CLOCK_MAX;
	update_irq(pca);
}

void pca9665_init(pca9665_t *pca, const i2c_bus_t *bus,
		void (*irq)(void *, int), void *opaque) {
	memset(pca, 0, sizeof(*pca));
	pca->bus = bus;
	pca->irq = irq;
	pca->opaque = opaque;
	pca9665_reset(pca);
}

/* operation is done, wait for the CPU */
static void hold(pca9665_t *pca, unsigned char status) {
	pca->status = status;
	pca->control |= CON_SI;
	pca->state = ST_HELD;
	pca->due = CLOCK_MAX;
}

/* send a START when requested and possible. There is no other master, so the
   bus is always free */
static void check_start(pca9665_t *pca, CLOCK now) {
	if (pca->state == ST_IDLE
		&& (pca->control & (CON_ENSIO | CON_STA | CON_SI)) == (CON_ENSIO | CON_STA)) {

		pca->state = ST_START;
		pca->due = (now < pca->ready ? pca->ready : now) + clocks_us(pca, 1);
	}
}

/* the next byte (8 bits and ACK) starts */
static void next_byte(pca9665_t *pca, CLOCK now) {
	if (pca->receiving) {
		pca->shift = 0;
	} else if (pca->control & CON_MODE) {
		pca->shift = pca->buffer[pca->index];
	} else {
		pca->shift = pca->data;
	}
	if (pca->address_byte) {
		pca->read_direction = pca->shift & 1;
	}
	pca->state = ST_BYTE;
	pca->due = now + clocks_us(pca, 9);
}

/* CPU has written the control register while SCL is held low */
static void resume(pca9665_t *pca, CLOCK now) {
	unsigned char status = pca->status;
	int count = pca->count & 0x7f;

	if (pca->control & CON_STO) {
		pca->state = ST_STOP;
		pca->due = now + clocks_us(pca, 1);
		return;
	}
	if (pca->control & CON_STA) {
		pca->state = ST_START;
		pca->due = now + clocks_us(pca, 2);
		return;
	}

	if (status == 0xfc) {
		status = pca->resume_status;
	}
	if ((pca->control & CON_MODE) && (count == 0 || count > PCA9665_BUFLEN)) {
		pca->resume_status = status;
		hold(pca, 0xfc);
		return;
	}

	pca->index = 0;
	pca->total = (pca->control & CON_MODE) ? count : 1;
	pca->address_byte = (status == 0x08 || status == 0x10);
	pca->receiving = !pca->address_byte && pca->read_direction
				&& (status == 0x40 || status == 0x50);
	next_byte(pca, now);
}

/* a byte has been received */
static void received(pca9665_t *pca, CLOCK now) {
	int buffered = pca->control & CON_MODE;
	int ack = buffered
		? (pca->index + 1 < pca->total || !(pca->count & 0x80))
		: (pca->control & CON_AA) != 0;

	pca->data = pca->bus->read(pca->bus->opaque, ack);
	if (buffered) {
		pca->buffer[pca->index] = pca->data;
		pca->index++;
		pca->count = (pca->count & 0x80) | pca->index;
		if (pca->index < pca->total) {
			next_byte(pca, now);
			return;
		}
	}
	pca->pointer = 0;
	hold(pca, ack ? 0x50 : 0x58);
}

/* a byte has been sent */
static void sent(pca9665_t *pca, CLOCK now) {
	int buffered = pca->control & CON_MODE;
	int address = pca->address_byte;
	int ack = address
		? pca->bus->address(pca->bus->opaque, pca->shift)
		: pca->bus->write(pca->bus->opaque, pca->shift);

	pca->address_byte = 0;
	if (buffered) {
		pca->index++;
		pca->count = (pca->count & 0x80) | pca->index;
	}
	if (address && pca->read_direction && ack) {
		if (buffered) {
			// goes on with receiving the data
			pca->receiving = 1;
			pca->index = 0;
			next_byte(pca, now);
		} else {
			hold(pca, 0x40);
		}
		return;
	}
	if (ack && buffered && pca->index < pca->total) {
		next_byte(pca, now);
		return;
	}
	pca->pointer = 0;
	if (address) {
		hold(pca, ack ? 0x18 : (pca->read_direction ? 0x48 : 0x20));
	} else {
		hold(pca, ack ? 0x28 : 0x30);
	}
}

void pca9665_service(pca9665_t *pca, CLOCK now) {
	int changed = 0;

	while (pca->due <= now) {
		CLOCK at = pca->due;

		pca->due = CLOCK_MAX;
		changed = 1;

		switch (pca->state) {
		case ST_START:
			hold(pca, pca->master_active ? 0x10 : 0x08);
			pca->master_active = 1;
			break;
		case ST_BYTE:
			if (pca->receiving) {
				received(pca, at);
			} else {
				sent(pca, at);
			}
			break;
		case ST_STOP:
			pca->bus->stop(pca->bus->opaque);
			pca->master_active = 0;
			pca->control &= ~CON_STO;
			pca->status = 0xf8;
			pca->state = ST_IDLE;
			check_start(pca, at);
			break;
		default:
			break;
		}
	}
	if (changed) {
		update_irq(pca);
	}
}

unsigned char pca9665_peek(const pca9665_t *pca, unsigned int reg) {
	switch (reg & 3) {
	case REG_STATUS:
		return pca->status;
	case REG_DATA:
		return (pca->control & CON_MODE) ? pca->buffer[pca->pointer] : pca->data;
	case REG_INDIRECT:
		switch (pca->indptr) {
		case IND_COUNT:		return pca->count;
		case IND_OWN:		return pca->own;
		case IND_SCLL:		return pca->scll;
		case IND_SCLH:		return pca->sclh;
		case IND_TIMEOUT:	return pca->timeout;
		case IND_MODE:		return pca->mode;
		default:		return 0;
		}
	default:
		return pca->control;
	}
}

static void inc_pointer(pca9665_t *pca) {
	if (pca->pointer < PCA9665_BUFLEN - 1) {
		pca->pointer++;
	}
}

unsigned char pca9665_read(pca9665_t *pca, unsigned int reg, CLOCK now) {
	unsigned char val;

	pca9665_service(pca, now);
	val = pca9665_peek(pca, reg);
	if ((reg & 3) == REG_DATA && (pca->control & CON_MODE)) {
		inc_pointer(pca);
	}
	return val;
}

static void write_indirect(pca9665_t *pca, unsigned char val) {
	switch (pca->indptr) {
	case IND_COUNT:
		pca->count = val;
		pca->pointer = 0;
		break;
	case IND_OWN:
		pca->own = val;
		break;
	case IND_SCLL:
		pca->scll = limit(val, min_low[pca->mode]);
		break;
	case IND_SCLH:
		pca->sclh = limit(val, min_high[pca->mode]);
		break;
	case IND_TIMEOUT:
		pca->timeout = val;
		break;
	case IND_RESET:
		if (pca->soft_first && val == 0x5a) {
			pca9665_reset(pca);
		} else {
			pca->soft_first = (val == 0xa5);
		}
		break;
	case IND_MODE:
		pca->mode = val & 3;
		break;
	default:
		break;
	}
}

static void write_control(pca9665_t *pca, unsigned char val, CLOCK now) {
	unsigned char old = pca->control;

	// SI is cleared with each write
	pca->control = val & (CON_AA | CON_ENSIO | CON_STA | CON_STO | CON_MODE);

	if (!(val & CON_ENSIO)) {
		// releases the bus, without a proper STOP
		pca->state = ST_IDLE;
		pca->master_active = 0;
		pca->due = CLOCK_MAX;
	} else {
		if (!(old & CON_ENSIO)) {
			pca->ready = now + STARTUP_US;
		}
		if (pca->state == ST_HELD) {
			resume(pca, now);
		} else {
			check_start(pca, now);
		}
	}
	update_irq(pca);
}

void pca9665_write(pca9665_t *pca, unsigned int reg, unsigned char val, CLOCK now) {

	pca9665_service(pca, now);

	if ((reg & 3) != REG_INDIRECT || pca->indptr != IND_RESET) {
		pca->soft_first = 0;
	}

	switch (reg & 3) {
	case REG_INDPTR:
		pca->indptr = val & 7;
		break;
	case REG_DATA:
		if (pca->control & CON_MODE) {
			pca->buffer[pca->pointer] = val;
			inc_pointer(pca);
		} else {
			pca->data = val;
		}
		break;
	case REG_INDIRECT:
		write_indirect(pca, val);
		break;
	default:
		write_control(pca, val, now);
		break;
	}
}

