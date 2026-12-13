#include <stdint.h>
#include <stdlib.h>

typedef struct {
	int freq;
	uint16_t format;
	uint8_t channels, silence;
	uint16_t samples, padding;
	uint32_t size;
	void (*callback)(void *, uint8_t *, int);
	void *userdata;
} spec;

static unsigned int received, crossings;
static unsigned int first_count, first_nonzero;
static unsigned int pending;
static int previous;

int SDL_InitSubSystem(uint32_t flags) { return 0; }
void SDL_QuitSubSystem(uint32_t flags) {}
const char *SDL_GetError(void) { return "test device failure"; }
uint32_t SDL_OpenAudioDevice(const char *name, int capture, const spec *wanted, spec *got, int changes)
{
	if (getenv("XCBM_TEST_NO_AUDIO")) return 0;
	if (wanted->freq != 44100 || wanted->channels != 1 ||
	    (wanted->format != 0x8010 && wanted->format != 0x9010) || wanted->callback)
		return 0;
	return 1;
}
void SDL_CloseAudioDevice(uint32_t id) {}
void SDL_PauseAudioDevice(uint32_t id, int pause) {}
uint32_t SDL_GetQueuedAudioSize(uint32_t id) {
	return getenv("XCBM_TEST_TIMING") ? pending * sizeof(int16_t) : 0;
}
int SDL_QueueAudio(uint32_t id, const void *data, uint32_t bytes)
{
	const int16_t *p = data;
	unsigned int i;
	for (i = 0; i < bytes / sizeof(*p); i++) {
		int sign = p[i] > 0;
		if (!first_count && p[i]) first_nonzero++;
		if (received && sign != previous) crossings++;
		previous = sign;
		received++;
	}
	if (!first_count) first_count = bytes / sizeof(*p);
	pending += bytes / sizeof(*p);
	return 0;
}
unsigned int test_received(void) { return received; }
unsigned int test_crossings(void) { return crossings; }
unsigned int test_first_count(void) { return first_count; }
unsigned int test_first_nonzero(void) { return first_nonzero; }
int test_consume(unsigned int count) {
	if (count > pending) return -1;
	pending -= count;
	return 0;
}
