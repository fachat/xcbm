#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "sound.h"

#define SAMPLE_RATE 44100
#define AMPLITUDE 6000
#define CHUNK_SAMPLES 512
#define AUDIO_PREROLL_SAMPLES (SAMPLE_RATE / 20)
#define FILTER_SCALE 65536

#ifdef HAVE_SDL2_HEADERS
#include <SDL2/SDL.h>
typedef SDL_AudioSpec audio_spec;
#define AUDIO_FORMAT AUDIO_S16SYS
#else
typedef struct {
	int freq;
	uint16_t format;
	uint8_t channels, silence;
	uint16_t samples, padding;
	uint32_t size;
	void (*callback)(void *, uint8_t *, int);
	void *userdata;
} audio_spec;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define AUDIO_FORMAT 0x9010
#else
#define AUDIO_FORMAT 0x8010
#endif
#endif

static void *library;
static struct {
	int (*InitSubSystem)(uint32_t);
	void (*QuitSubSystem)(uint32_t);
	const char *(*GetError)(void);
	uint32_t (*OpenAudioDevice)(const char *, int, const audio_spec *, audio_spec *, int);
	void (*CloseAudioDevice)(uint32_t);
	void (*PauseAudioDevice)(uint32_t, int);
	int (*QueueAudio)(uint32_t, const void *, uint32_t);
	uint32_t (*GetQueuedAudioSize)(uint32_t);
} sdl;

static uint32_t device;
static alarm_t audio_alarm;
static unsigned int clock_rate;
static alarm_context_t *sound_clock;	/* set by sound_init() */
static int enabled = 1;
static CLOCK last_clock;
static uint64_t phase;
static int64_t integral;
static int level = 1;
static int64_t dc;
static int16_t samples[CHUNK_SAMPLES];
static unsigned int sample_count;

static void flush_samples(void)
{
	if (!sample_count) return;
	/* Bound latency when emulation runs faster than real time. */
	if (sdl.GetQueuedAudioSize(device) < SAMPLE_RATE * sizeof(int16_t) / 8 &&
	    sdl.QueueAudio(device, samples, sample_count * sizeof(int16_t)) < 0)
		logout(0, "SDL audio queue failed: %s", sdl.GetError());
	sample_count = 0;
}

static void render_until(CLOCK now)
{
	CLOCK remaining = now - last_clock;
	/* When it is switched on, there may still be an event from just before */
	if (remaining > (CLOCK)-1 / 2) return;
	last_clock = now;
	while (remaining) {
		uint64_t span = (clock_rate - phase + SAMPLE_RATE - 1) / SAMPLE_RATE;
		uint64_t units;
		if (span > remaining) span = remaining;
		units = span * SAMPLE_RATE;
		remaining -= span;
		while (units) {
			uint64_t part = clock_rate - phase;
			if (part > units) part = units;
			integral += (int64_t)(level ? AMPLITUDE : -AMPLITUDE) * part;
			phase += part;
			units -= part;
			if (phase == clock_rate) {
				int64_t value = integral * FILTER_SCALE / clock_rate;
				/* AC coupling removes the stationary CB2 level. */
				dc += (value - dc) / 256;
				samples[sample_count++] = (value - dc) / FILTER_SCALE;
				phase = 0;
				integral = 0;
				if (sample_count == CHUNK_SAMPLES) flush_samples();
			}
		}
	}
}

void sound_set_level(uchar new_level, CLOCK clock)
{
	if (device) render_until(clock);
	level = !!new_level;
}

static void audio_tick(alarm_t *alarm, CLOCK current)
{
	render_until(alarm->clk);
	flush_samples();
	set_alarm_clock(alarm, alarm->clk + clock_rate / 200);
}

void sound_cleanup(void)
{
	if (device) {
		clr_alarm_clock(&audio_alarm);
		sdl.CloseAudioDevice(device);
		device = 0;
		sdl.QuitSubSystem(0x10);
	}
	if (library) {
		dlclose(library);
		library = NULL;
	}
}

static int open_device(void)
{
	static int registered;
	audio_spec wanted;
	library = dlopen("libSDL2-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
	if (!library) library = dlopen("libSDL2.so", RTLD_LAZY | RTLD_LOCAL);
#ifdef __APPLE__
	if (!library) library = dlopen("libSDL2-2.0.0.dylib", RTLD_LAZY | RTLD_LOCAL);
	if (!library) library = dlopen("libSDL2.dylib", RTLD_LAZY | RTLD_LOCAL);
#endif
	if (!library) {
		logout(0, "SDL audio unavailable: %s", dlerror());
		return -1;
	}
#define LOAD(name) do { \
		*(void **)(&sdl.name) = dlsym(library, "SDL_" #name); \
		if (!sdl.name) { \
			logout(0, "SDL audio: missing SDL_%s", #name); \
			sound_cleanup(); \
			return -1; \
		} \
	} while (0)
	LOAD(InitSubSystem);
	LOAD(QuitSubSystem);
	LOAD(GetError);
	LOAD(OpenAudioDevice);
	LOAD(CloseAudioDevice);
	LOAD(PauseAudioDevice);
	LOAD(QueueAudio);
	LOAD(GetQueuedAudioSize);
#undef LOAD
	if (sdl.InitSubSystem(0x10) < 0) {
		logout(0, "SDL audio initialization failed: %s", sdl.GetError());
		sound_cleanup();
		return -1;
	}
	memset(&wanted, 0, sizeof(wanted));
	wanted.freq = SAMPLE_RATE;
	wanted.format = AUDIO_FORMAT;
	wanted.channels = 1;
	wanted.samples = CHUNK_SAMPLES;
	device = sdl.OpenAudioDevice(NULL, 0, &wanted, NULL, 0);
	if (!device) {
		logout(0, "SDL audio device unavailable: %s", sdl.GetError());
		sdl.QuitSubSystem(0x10);
		sound_cleanup();
		return -1;
	}
	/* Keep the device fed while the 16 ms CPU speed limiter sleeps. */
	{
		int16_t silence[AUDIO_PREROLL_SAMPLES] = {0};
		if (sdl.QueueAudio(device, silence, sizeof(silence)) < 0) {
			logout(0, "SDL audio preroll failed: %s", sdl.GetError());
			sdl.CloseAudioDevice(device);
			device = 0;
			sdl.QuitSubSystem(0x10);
			sound_cleanup();
			return -1;
		}
	}
	last_clock = sound_clock->clk;
	phase = 0;
	integral = 0;
	dc = (int64_t)(level ? AMPLITUDE : -AMPLITUDE) * FILTER_SCALE;
	sample_count = 0;
	alarm_init(&audio_alarm, "SDL audio", sound_clock, audio_tick, 0, NULL);
	set_alarm_clock(&audio_alarm, sound_clock->clk + clock_rate / 200);
	if (!registered && atexit(sound_cleanup) != 0) {
		logout(0, "SDL audio: could not register cleanup");
		sound_cleanup();
		return -1;
	}
	registered = 1;
	sdl.PauseAudioDevice(device, 0);
	return 0;
}

int sound_init(alarm_context_t *clock, unsigned int cycles_per_second)
{
	if (cycles_per_second < 200) {
		logout(0, "SDL audio: invalid VIA clock rate");
		return -1;
	}
	sound_clock = clock;
	clock_rate = cycles_per_second;
	level = 1;
	return enabled ? open_device() : 0;
}

int sound_set_enabled(int on)
{
	enabled = on;
	if (!sound_clock) return 0;
	if (!on) {
		sound_cleanup();
		return 0;
	}
	return device ? 0 : open_device();
}

int sound_is_open(void)
{
	return device != 0;
}
