// Commander X16 Emulator
// Copyright (c) 2019 Michael Steil
// Copyright (c) 2020 Frank van den Hoef
// All rights reserved. License: 2-clause BSD
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rtc.h"

enum {
	SRWRITE = 0x01, EEWRITE = 0x02, EEREAD = 0x03, EEWRDI = 0x04,
	SRREAD = 0x05, EEWREN = 0x06, WRITE = 0x12, READ = 0x13,
	UNLOCK = 0x14, IDWRITE = 0x32, IDREAD = 0x33, CLRRAM = 0x54
};

static uint8_t regs[0x60], snapshot[0x60], eeprom[128], id[16];
static uint8_t status, command, address, unlock_step;
static bool selected, write_enable, wrote;
static unsigned int phase;
static char rtc_path[PATH_MAX];
static struct timespec last_tick;
static long remainder_ns;
bool rtc_attached;

/* optional time source (e.g. the emulated time), else the host clock */
static unsigned long long (*time_source_ns)(void);

static void get_time(struct timespec *t)
{
	if (time_source_ns) {
		unsigned long long ns = time_source_ns();
		t->tv_sec = (time_t)(ns / 1000000000ULL);
		t->tv_nsec = (long)(ns % 1000000000ULL);
		return;
	}
	if (clock_gettime(CLOCK_MONOTONIC, t)) {
		perror("RTC monotonic clock");
		exit(EXIT_FAILURE);
	}
}

void rtc_set_time_source(unsigned long long (*ns)(void))
{
	struct timespec now;
	time_source_ns = ns;
	get_time(&now);
	last_tick = now;
	remainder_ns = 0;
}

static int bcd(int n) { return (n / 10) * 16 + n % 10; }
static int unbcd(int n) { return (n >> 4) * 10 + (n & 15); }

static int days_in_month(int year, int month)
{
	static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
	return days[month - 1] + (month == 2 && year % 4 == 0);
}

static int weekday(int year, int month, int day)
{
	static const int offsets[] = {0,3,2,5,0,3,5,1,4,6,2,4};
	if (month < 3) year--;
	return (year + year / 4 - year / 100 + year / 400 +
		offsets[month - 1] + day) % 7;
}

static int hour_value(uint8_t value)
{
	int h = unbcd(value & ((value & 0x40) ? 0x1f : 0x3f));
	if (value & 0x40) {
		if (h < 1 || h > 12) return -1;
		h = h % 12 + ((value & 0x20) ? 12 : 0);
	}
	return h;
}

static uint8_t hour_register(int hour, uint8_t old)
{
	if (old & 0x40) {
		int h = hour % 12;
		return (old & 0xc0) | (hour >= 12 ? 0x20 : 0) | bcd(h ? h : 12);
	}
	return (old & 0x80) | bcd(hour);
}

static void check_alarms(int from, int to)
{
	int n;
	for (n = 0; n < 2; n++) {
		int base = n ? 0x12 : 0x0c;
		int dayreg = n ? 0x16 : 0x0f;
		int mask = (regs[dayreg] >> 4) & 7;
		int sec = base + (n ? 1 : 0);
		bool match = false;
		if (!(regs[8] & (0x10 << n))) continue;
		switch (mask) {
		case 0: match = from == 0 && (regs[sec] & 0x7f) == (regs[1] & 0x7f); break;
		case 1: match = from == 0 && (regs[sec + 1] & 0x7f) == (regs[2] & 0x7f); break;
		case 2: match = from == 0 && hour_value(regs[sec + 2]) == hour_value(regs[3]); break;
		case 3: match = from == 0 && (regs[dayreg] & 7) == (regs[4] & 7); break;
		case 4: match = from == 0 && (regs[dayreg + 1] & 0x3f) == (regs[5] & 0x3f); break;
		case 5: match = n && unbcd(regs[base]) >= from && unbcd(regs[base]) <= to; break;
		case 7:
			match = from == 0 && (regs[sec] & 0x7f) == (regs[1] & 0x7f) &&
				(regs[sec + 1] & 0x7f) == (regs[2] & 0x7f) &&
				hour_value(regs[sec + 2]) == hour_value(regs[3]) &&
				(regs[dayreg] & 7) == (regs[4] & 7) &&
				(regs[dayreg + 1] & 0x3f) == (regs[5] & 0x3f) &&
				(n || (regs[0x11] & 0x1f) == (regs[6] & 0x1f));
			break;
		}
		if (match) regs[dayreg] |= 8;
	}
}

static bool valid_calendar(void)
{
	int year = unbcd(regs[7]), month = unbcd(regs[6] & 0x1f);
	int day = unbcd(regs[5] & 0x3f), hour = hour_value(regs[3]);
	return year <= 99 && month >= 1 && month <= 12 && day >= 1 &&
		day <= days_in_month(year, month) && hour >= 0 && hour < 24 &&
		unbcd(regs[2] & 0x7f) < 60 && unbcd(regs[1] & 0x7f) < 60 &&
		unbcd(regs[0]) < 100 && (regs[4] & 7) != 0;
}

static void advance_second(void)
{
	int v = unbcd(regs[1] & 0x7f) + 1;
	if (v < 60) { regs[1] = 0x80 | bcd(v); return; }
	regs[1] = 0x80;
	v = unbcd(regs[2] & 0x7f) + 1;
	if (v < 60) { regs[2] = bcd(v); return; }
	regs[2] = 0;
	v = hour_value(regs[3]) + 1;
	if (v < 24) { regs[3] = hour_register(v, regs[3]); return; }
	regs[3] = hour_register(0, regs[3]);
	regs[4] = (regs[4] & ~7) | ((regs[4] & 7) % 7 + 1);
	v = unbcd(regs[5] & 0x3f) + 1;
	if (v <= days_in_month(unbcd(regs[7]), unbcd(regs[6] & 0x1f))) {
		regs[5] = bcd(v);
		return;
	}
	regs[5] = 1;
	v = unbcd(regs[6] & 0x1f) + 1;
	if (v <= 12) { regs[6] = (regs[6] & 0x20) | bcd(v); return; }
	regs[7] = bcd((unbcd(regs[7]) + 1) % 100);
	regs[6] = 1 | (unbcd(regs[7]) % 4 == 0 ? 0x20 : 0);
}

static void tick(void)
{
	struct timespec now;
	long long ns, ticks;
	int current, step;
	get_time(&now);
	ns = (long long)(now.tv_sec - last_tick.tv_sec) * 1000000000LL +
		now.tv_nsec - last_tick.tv_nsec + remainder_ns;
	last_tick = now;
	if (!(regs[1] & 0x80) || !valid_calendar()) {
		remainder_ns = 0;
		return;
	}
	ticks = ns / 10000000;
	remainder_ns = ns % 10000000;
	current = unbcd(regs[0]);
	while (ticks > 0) {
		step = ticks < 100 - current ? (int)ticks : 100 - current;
		if (current + step < 100) {
			check_alarms(current + 1, current + step);
			current += step;
		} else {
			if (current < 99) check_alarms(current + 1, 99);
			advance_second();
			current = 0;
			check_alarms(0, 0);
		}
		ticks -= step;
	}
	regs[0] = bcd(current);
}

static void reset_clock(const struct tm *t)
{
	memset(regs, 0, sizeof(regs));
	regs[1] = 0x80 | bcd(t->tm_sec);
	regs[2] = bcd(t->tm_min);
	regs[3] = bcd(t->tm_hour);
	regs[4] = 0x20 | (t->tm_wday + 1);
	regs[5] = bcd(t->tm_mday);
	regs[6] = bcd(t->tm_mon + 1) | (t->tm_year % 4 == 0 ? 0x20 : 0);
	regs[7] = bcd(t->tm_year % 100);
	remainder_ns = 0;
	get_time(&last_tick);
}

static int save_image(void)
{
	FILE *f;
	uint8_t data[sizeof(eeprom) + sizeof(id) + 1];
	if (!rtc_attached) return 0;
	memcpy(data, eeprom, sizeof(eeprom));
	memcpy(data + sizeof(eeprom), id, sizeof(id));
	data[sizeof(data) - 1] = status;
	f = fopen(rtc_path, "wb");
	if (!f) { perror(rtc_path); return -1; }
	if (fwrite(data, 1, sizeof(data), f) != sizeof(data)) {
		perror(rtc_path);
		fclose(f);
		return -1;
	}
	if (fclose(f)) { perror(rtc_path); return -1; }
	return 0;
}

static void save_at_exit(void) { (void)save_image(); }

void rtc_init(void)
{
	static bool cleanup_registered;
	time_t now = time(NULL);
	struct tm t;
	if (now == (time_t)-1 || !localtime_r(&now, &t)) {
		fprintf(stderr, "Cannot read host clock for RTC\n");
		exit(EXIT_FAILURE);
	}
	if (!cleanup_registered) {
		if (atexit(save_at_exit)) {
			fprintf(stderr, "Cannot register RTC cleanup\n");
			exit(EXIT_FAILURE);
		}
		cleanup_registered = true;
	}
	memset(eeprom, 0xff, sizeof(eeprom));
	memset(id, 0xff, sizeof(id));
	status = command = address = unlock_step = 0;
	selected = write_enable = wrote = rtc_attached = false;
	phase = 0;
	rtc_path[0] = '\0';
	reset_clock(&t);
}

static int parse_start(const char *text, struct tm *result)
{
	struct tm t = {0};
	char digits[5];
	int values[5], lengths[] = {4, 2, 2, 2, 2};
	int i, pos = 0;
	if (strlen(text) != 13 || text[8] != '-') return -1;
	for (i = 0; i < 5; i++) {
		int j;
		if (i == 3) pos++;
		for (j = 0; j < lengths[i]; j++)
			if (!isdigit((unsigned char)text[pos + j])) return -1;
		memcpy(digits, text + pos, lengths[i]);
		digits[lengths[i]] = '\0';
		values[i] = atoi(digits);
		pos += lengths[i];
	}
	if (values[0] < 2000 || values[0] > 2099 ||
	    values[1] < 1 || values[1] > 12 || values[2] < 1 ||
	    values[2] > days_in_month(values[0], values[1]) ||
	    values[3] > 23 || values[4] > 59) return -1;
	t.tm_year = values[0] - 1900;
	t.tm_mon = values[1] - 1;
	t.tm_mday = values[2];
	t.tm_wday = weekday(values[0], values[1], values[2]);
	t.tm_hour = values[3];
	t.tm_min = values[4];
	t.tm_sec = 0;
	*result = t;
	return 0;
}

int rtc_check_start(const char *text)
{
	struct tm t;
	return parse_start(text, &t);
}

int rtc_set_start(const char *text)
{
	struct tm t;
	if (parse_start(text, &t)) return -1;
	reset_clock(&t);
	return 0;
}

int rtc_set_path(const char *path)
{
	FILE *f;
	uint8_t data[sizeof(eeprom) + sizeof(id) + 1];
	size_t n;
	if (!*path || strlen(path) >= sizeof(rtc_path)) {
		fprintf(stderr, "Invalid RTC EEPROM path\n");
		return -1;
	}
	if (rtc_attached && save_image()) return -1;
	f = fopen(path, "rb");
	if (!f && errno != ENOENT) { perror(path); return -1; }
	if (f) {
		n = fread(data, 1, sizeof(data), f);
		if (ferror(f) || (n != 128 && n != sizeof(data)) || fgetc(f) != EOF) {
			fprintf(stderr, "Invalid RTC EEPROM image: %s\n", path);
			fclose(f);
			return -1;
		}
		if (fclose(f)) { perror(path); return -1; }
		memcpy(eeprom, data, sizeof(eeprom));
		memset(id, 0xff, sizeof(id));
		status = 0;
		if (n == sizeof(data)) {
			memcpy(id, data + sizeof(eeprom), sizeof(id));
			status = data[sizeof(data) - 1] & 0x8c;
		}
	} else {
		memset(eeprom, 0xff, sizeof(eeprom));
		memset(id, 0xff, sizeof(id));
		status = 0;
	}
	strcpy(rtc_path, path);
	rtc_attached = true;
	return 0;
}

void rtc_select(bool select)
{
	if (selected && !select) {
		if (command == EEWREN && phase == 1) write_enable = true;
		if (command == EEWRDI && phase == 1) write_enable = false;
		if ((command == EEWRITE || command == IDWRITE || command == SRWRITE) && wrote)
			write_enable = false;
		if (command == IDWRITE && wrote) unlock_step = 0;
	}
	if (!selected && select) {
		phase = 0;
		command = 0;
		wrote = false;
	}
	selected = select;
}

uint8_t rtc_handle(uint8_t in)
{
	uint8_t out = 0xff;
	if (!selected) return out;
	if (!phase) {
		command = in;
		phase = 1;
		if (command == READ) {
			tick();
			memcpy(snapshot, regs, sizeof(regs));
		}
		return out;
	}
	if (command == SRREAD) return status | (write_enable ? 2 : 0);
	if (command == SRWRITE) {
		if (write_enable && !wrote) { status = in & 0x8c; wrote = true; }
		return out;
	}
	if (command == UNLOCK) {
		if (phase == 1) {
			unlock_step = in == 0x55 ? 1 :
				(in == 0xaa && unlock_step == 1 ? 2 : 0);
			phase++;
		}
		return out;
	}
	if (command == CLRRAM) {
		if (phase++ == 1) memset(regs + 0x20, 0, 64);
		return out;
	}
	if (command != READ && command != WRITE && command != EEREAD &&
	    command != EEWRITE && command != IDREAD && command != IDWRITE)
		return out;
	if (phase == 1) {
		address = in;
		phase = 2;
		return out;
	}
	switch (command) {
	case READ:
		if (address < sizeof(regs)) out = snapshot[address];
		address = address == 0x5f ? 0 : address + 1;
		break;
	case WRITE:
		tick();
		if (address < sizeof(regs)) {
			if (address == 4) in = (in & 0x0f) | (regs[1] & 0x80 ? 0x20 : 0);
			if (address == 6) in = (in & 0x1f) | (regs[6] & 0x20);
			if (address != 0x0a && address != 0x0b &&
			    (address < 0x18 || address >= 0x20)) {
				if (address == 0x0f || address == 0x16)
					in = (in & ~8) | (in & regs[address] & 8);
				regs[address] = in;
				if (address == 1)
					regs[4] = (regs[4] & ~0x20) | (in & 0x80 ? 0x20 : 0);
				if (address == 7)
					regs[6] = (regs[6] & ~0x20) | (unbcd(in) % 4 == 0 ? 0x20 : 0);
			}
		}
		address = address == 0x5f ? 0 : address + 1;
		break;
	case EEREAD:
		out = eeprom[address++ & 0x7f];
		break;
	case EEWRITE: {
		int a = address & 0x7f;
		int protection = (status >> 2) & 3;
		int start = protection == 0 ? 128 : protection == 1 ? 96 :
			protection == 2 ? 64 : 0;
		if (write_enable) {
			if (a < start) eeprom[a] = in;
			wrote = true;
		}
		address = (address & 0xf8) | ((address + 1) & 7);
		break;
	}
	case IDREAD:
		out = id[address++ & 15];
		break;
	case IDWRITE:
		if (write_enable && unlock_step == 2) {
			id[address & 15] = in;
			wrote = true;
		}
		address = (address & 0xf8) | ((address + 1) & 7);
		break;
	}
	return out;
}

