// Commander X16 Emulator
// Copyright (c) 2019 Michael Steil
// All rights reserved. License: 2-clause BSD
#ifndef _RTC_H
#define _RTC_H
#include <stdint.h>
#include <stdbool.h>

extern bool rtc_attached;
int rtc_set_path(const char *path);
int rtc_set_start(const char *value);
int rtc_check_start(const char *value);
void rtc_init(void);

/* let the clock run on the given time (in ns, e.g. the emulated time),
   instead of the host clock */
void rtc_set_time_source(unsigned long long (*ns)(void));

void rtc_select(bool select);
uint8_t rtc_handle(uint8_t inbyte);

#endif

