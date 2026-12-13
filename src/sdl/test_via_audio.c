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
	assert(received && crossings);
	assert(sound_init(&bus.actx, 1000000) == 0);
	via.set_cb2_out = sound_set_level;
	via_wr(&via, VIA_T2LL, 248);
	via_wr(&via, VIA_ACR, 4 << 2);
	via_wr(&via, VIA_SR, 0x55);
	advance_clock(&bus.actx, 1000000);
	assert(received() == 44100);
	assert(crossings() >= 1996 && crossings() <= 2000);
	sound_cleanup();
	dlclose(lib);
	puts("VIA to SDL audio integration passed");
	return 0;
}
