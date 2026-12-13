// Commander X16 Emulator
// Copyright (c) 2019 Michael Steil
// Copyright (c) 2020 Frank van den Hoef
// All rights reserved. License: 2-clause BSD
#ifndef __APPLE__
#define _XOPEN_SOURCE   600
#define _POSIX_C_SOURCE 1
#endif

#include <limits.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "rtc.h"
#include "files.h"

#include "log.h"

#define VERBOSE 2

static FILE *rtc_file = NULL;
static char rtc_path[PATH_MAX] = "";
bool rtc_attached = false;

static int rtc_ptr = 0;
static char rtc_sram[64];
static char rtc_eeprom[128];

static bool selected = false;

/*
 * Status of the command sequence
 */
enum {
	P_OFF	=0,	// no command received yet
	P_ADDR	=1,	// command rx'd, address is next
	P_CMD	=2,	// execute command
} RTC_PHASE;

static int cmd_phase = P_OFF;
static int cmd_addr;

/*
 * Commands
 */
enum {
	EEREAD	=0x03,	// read data from EEPROM at selected address
	EEWRITE	=0x02,	// write data to EEPROM
	EEWRDI	=0x04,	// Reset the write latch enable (disable writes)
	EEWREN	=0x06,	// set the write latch enable (enable writes)
	SRREAD	=0x05,	// read STATUS register
	SRWRITE	=0x01,	// write STATUS register
	READ	=0x13,	// read data from RTC/SRAM
	WRITE	=0x12,	// write data to RTC/SRAM
	UNLOCK	=0x14,	// Unlock the protected EEPROM block for writes
	IDWRITE	=0x32,	// Write data to protected EEPROM nlock
	IDREAD	=0x33,	// read data from protected EEPROM block
	CLRRAM	=0x54,	// clear all SRAM to 0
} RTC_CMD;

/* This routine is called on init, to set up the
 * actual clock offset.
 *
 * TODO: This is not implemented yet.
 */
void rtc_init() 
{
	cmd_phase = P_OFF;

	memset(rtc_sram, 64, 1);
	memset(rtc_eeprom, 128, 1);
}

static void rtc_detach()
{
	if (rtc_attached) {
		logout(0, "RTC file detached.");
		rtc_attached = false;
		cmd_phase = P_OFF;
	}
}

void
rtc_set_path(char const *path)
{
	rtc_detach();

	strncpy(rtc_path, path, PATH_MAX);
	rtc_path[PATH_MAX-1] = '\0';

	rtc_attach();
}

static bool
rtc_path_is_set()
{
	return strlen(rtc_path) > 0;
}

void
rtc_attach()
{
	if (!rtc_attached && rtc_path_is_set()) {
		logout(0, "RTC file attached.");
		rtc_attached = true;
	}
}

void
rtc_select(bool select)
{
	selected = select;
#if defined(VERBOSE) && VERBOSE >= 2
	if (selected) {
		logout(0, "*** RTC card select: %u", select);
	}
#endif
}


uint8_t
rtc_handle(uint8_t inbyte)
{
	if (!selected || (rtc_file == NULL)) {
		return 0xFF;
	}
	// printf("rtc_handle: %02X\n", inbyte);

	uint8_t outbyte = 0xFF;

	if (inbyte == 0xFF) {
		// send response data

	} else {
		// rxbuf[rxbuf_idx++] = inbyte;

	}
	return outbyte;
}

