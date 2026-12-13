#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "types.h"
#include "config.h"
#include "spi.h"

static bool sd_selected, rtc_selected;
static int sd_transfers, rtc_transfers;

void sdcard_select(bool select) { sd_selected = select; }
uint8_t sdcard_handle(uint8_t value) { (void)value; sd_transfers++; return 0x33; }
void rtc_select(bool select) { rtc_selected = select; }
uint8_t rtc_handle(uint8_t value) { (void)value; rtc_transfers++; return 0x55; }
void config_register(config_t *config) { (void)config; }
int loadrom(const char *dir, const char *name, uchar *data, size_t size)
{
	(void)dir; (void)name; (void)data; (void)size;
	return 0;
}
char *logout_x(const char *file, int line, int level, char *format, ...)
{
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}

int main(void)
{
	spi_start();
	spi_wr(0, 3);
	assert(sd_selected && !rtc_selected);
	spi_wr(0, 5);
	assert(!sd_selected && rtc_selected);
	assert(spi_rd(0) == 5);
	spi_wr(1, 0x13);
	assert(rtc_transfers == 1 && sd_transfers == 0);
	assert(spi_peek(2) == 0x55);
	spi_wr(0, 3);
	assert(sd_selected && !rtc_selected);
	spi_wr(1, 0xff);
	assert(sd_transfers == 1);
	puts("SPI RTC selection tests passed");
	return 0;
}
