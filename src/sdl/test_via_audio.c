#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "bus.h"
#include "via.h"
#include "sound.h"

char *logout_x(const char *file, int line, int priority, char *format, ...) { return NULL; }

int main(void)
{
	BUS bus;
	VIA via;
	void *lib;
	unsigned int (*received)(void), (*crossings)(void);
	unsigned int (*first_count)(void), (*first_nonzero)(void);
	int (*consume)(unsigned int);
	alarm_context_init(&bus.actx, "test");
	via_init(&via, &bus, "test");
	if (getenv("XCBM_TEST_NO_AUDIO")) {
		assert(sound_init(&bus.actx, 1000000) == -1);
		return 0;
	}
	lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW);
	assert(lib);
	*(void **)(&received) = dlsym(lib, "test_received");
	*(void **)(&crossings) = dlsym(lib, "test_crossings");
	*(void **)(&first_count) = dlsym(lib, "test_first_count");
	*(void **)(&first_nonzero) = dlsym(lib, "test_first_nonzero");
	*(void **)(&consume) = dlsym(lib, "test_consume");
	assert(received && crossings && first_count && first_nonzero && consume);
	assert(sound_init(&bus.actx, 1000000) == 0);
	assert(first_count() == 2205 && first_nonzero() == 0);
	if (getenv("XCBM_TEST_TIMING")) {
		unsigned int i, previous = 0;
		for (i = 1; i <= 200; i++) {
			unsigned int elapsed = i * 16 * 44100 / 1000;
			/* The audio thread consumes while the CPU sleeps for 16 ms. */
			assert(consume(elapsed - previous) == 0);
			previous = elapsed;
			advance_clock(&bus.actx, 16000);
		}
		sound_cleanup();
		dlclose(lib);
		puts("SDL audio throttle timing passed");
		return 0;
	}
	via.set_cb2_out = sound_set_level;
	via_wr(&via, VIA_T2LL, 248);
	via_wr(&via, VIA_ACR, 4 << 2);
	via_wr(&via, VIA_SR, 0x55);
	advance_clock(&bus.actx, 1000000);
	assert(received() == 44100 + 2205);
	assert(crossings() >= 1996 && crossings() <= 2000);

	/* switch it off: no output any more */
	{
		unsigned int before = received();
		assert(sound_is_open());
		assert(sound_set_enabled(0) == 0 && !sound_is_open());
		advance_clock(&bus.actx, 1000000);
		assert(received() == before);
		/* and on again. An event from just before must not fill up the queue */
		assert(sound_set_enabled(1) == 0 && sound_is_open());
		sound_set_level(1, bus.actx.clk - 50);
		assert(received() == before + 2205);
		advance_clock(&bus.actx, 1000000);
		assert(received() == before + 44100 + 2205);
	}
	sound_cleanup();
	dlclose(lib);
	puts("VIA to SDL audio integration passed");
	return 0;
}
