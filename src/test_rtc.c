#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "rtc.h"

static struct timespec fake_time;
static time_t fake_wall_time = 1704067200;
static char path[] = "/tmp/xcbm-rtc-test-XXXXXX";
static pid_t owner;
static void cleanup(void) { if (getpid() == owner) unlink(path); }
int __wrap_clock_gettime(clockid_t clock, struct timespec *result)
{
	assert(clock == CLOCK_MONOTONIC);
	*result = fake_time;
	return 0;
}
time_t __wrap_time(time_t *result)
{
	if (result) *result = fake_wall_time;
	return fake_wall_time;
}

static void advance(long seconds, long nanos)
{
	fake_time.tv_sec += seconds;
	fake_time.tv_nsec += nanos;
	if (fake_time.tv_nsec >= 1000000000) {
		fake_time.tv_sec++;
		fake_time.tv_nsec -= 1000000000;
	}
}

static void begin(uint8_t command)
{
	rtc_select(true);
	rtc_handle(command);
}
static void end(void) { rtc_select(false); }
static void cmd(uint8_t command) { begin(command); end(); }
static void put(uint8_t command, uint8_t address, uint8_t value)
{
	begin(command);
	rtc_handle(address);
	rtc_handle(value);
	end();
}
static uint8_t get(uint8_t command, uint8_t address)
{
	uint8_t value;
	begin(command);
	rtc_handle(address);
	value = rtc_handle(0xff);
	end();
	return value;
}
static uint8_t status(void)
{
	uint8_t value;
	begin(5);
	value = rtc_handle(0xff);
	end();
	return value;
}

int main(void)
{
	int fd, child_status;
	pid_t child;
	owner = getpid();
	assert(atexit(cleanup) == 0);
	assert(setenv("TZ", "UTC", 1) == 0);
	tzset();
	rtc_init();
	assert(get(0x13, 5) == 1 && get(0x13, 6) == 0x21);
	assert(get(0x13, 7) == 0x24);
	fake_wall_time += 86400 * 30;
	advance(1, 0);
	assert(get(0x13, 1) == 0x81 && get(0x13, 5) == 1);
	assert(rtc_set_start("20240229-2359") == 0);
	assert(rtc_check_start("20230229-2359") != 0);
	assert(rtc_check_start("20240229-2460") != 0);
	assert(rtc_check_start("20240229-2359x") != 0);
	assert(get(0x13, 5) == 0x29);
	assert((get(0x13, 4) & 7) == 5);
	assert(get(0x13, 6) == 0x22);
	assert(get(0x13, 7) == 0x24);
	begin(0x13);
	rtc_handle(1);
	advance(2, 0);
	assert(rtc_handle(0xff) == 0x80);
	end();
	assert(get(0x13, 1) == 0x82);
	assert(rtc_set_start("20240229-2359") == 0);
	advance(61, 120000000);
	assert(get(0x13, 0) == 0x12);
	assert(get(0x13, 1) == 0x81);
	assert(get(0x13, 2) == 0);
	assert(get(0x13, 3) == 0);
	assert(get(0x13, 5) == 1 && get(0x13, 6) == 0x23);

	put(0x12, 1, 0x10);
	advance(120, 0);
	assert(get(0x13, 1) == 0x10);
	assert(!(get(0x13, 4) & 0x20));
	put(0x12, 1, 0x90);
	put(0x12, 3, 0x71);
	advance(1, 0);
	assert(get(0x13, 1) == 0x91 && get(0x13, 3) == 0x71);
	put(0x12, 0x20, 0xff);
	put(0x12, 0x5f, 0x42);
	assert(get(0x13, 0x20) == 0xff && get(0x13, 0x5f) == 0x42);
	begin(0x54); rtc_handle(0); end();
	assert(get(0x13, 0x20) == 0 && get(0x13, 0x5f) == 0);

	put(0x12, 0x0c, 0x92);
	put(0x12, 0x0f, 0);
	put(0x12, 8, 0x10);
	advance(1, 0);
	assert(get(0x13, 0x0f) & 8);
	put(0x12, 0x0f, 0);
	assert(!(get(0x13, 0x0f) & 8));

	assert(get(3, 0) == 0xff);
	put(2, 0, 0x42);
	assert(get(3, 0) == 0xff);
	cmd(6);
	assert(status() & 2);
	begin(2);
	rtc_handle(7);
	rtc_handle(0x12);
	rtc_handle(0x34);
	end();
	assert(!(status() & 2));
	assert(get(3, 7) == 0x12 && get(3, 0) == 0x34);
	cmd(6);
	begin(1); rtc_handle(0x0c); end();
	cmd(6);
	put(2, 0, 0x56);
	assert(get(3, 0) == 0x34);
	cmd(6);
	begin(1); rtc_handle(0); end();
	cmd(6);
	put(0x32, 0, 0x11);
	assert(get(0x33, 0) == 0xff);
	cmd(6);
	begin(0x14); rtc_handle(0x55); end();
	begin(0x14); rtc_handle(0xaa); end();
	put(0x32, 0, 0x11);
	assert(get(0x33, 0) == 0x11);

	fd = mkstemp(path);
	assert(fd >= 0);
	assert(close(fd) == 0 && unlink(path) == 0);
	child = fork();
	assert(child >= 0);
	if (!child) {
		assert(rtc_set_path(path) == 0);
		cmd(6);
		put(2, 0x7f, 0xab);
		cmd(6);
		begin(1); rtc_handle(4); end();
		cmd(6);
		begin(0x14); rtc_handle(0x55); end();
		begin(0x14); rtc_handle(0xaa); end();
		put(0x32, 3, 0x5a);
		exit(0);
	}
	assert(waitpid(child, &child_status, 0) == child);
	assert(WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0);
	assert(rtc_set_path(path) == 0);
	assert(get(3, 0x7f) == 0xab && get(0x33, 3) == 0x5a);
	assert((status() & 0x0c) == 4);
	puts("RTC tests passed");
	return 0;
}
