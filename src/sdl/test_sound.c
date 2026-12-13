#include <assert.h>
#include <stdio.h>

#include "sound.c"

char *logout_x(const char *file, int line, int priority, char *format, ...) { return NULL; }

static unsigned int received, crossings;
static int previous;
static int expect_silence;
static unsigned int nonzero;
static uint32_t queued_size(uint32_t id) { return 0; }
static int queue(uint32_t id, const void *data, uint32_t bytes)
{
	const int16_t *p = data;
	unsigned int i;
	for (i = 0; i < bytes / sizeof(*p); i++) {
		int sign = p[i] > 0;
		if (expect_silence && p[i]) nonzero++;
		if (received && sign != previous) crossings++;
		previous = sign;
		received++;
	}
	return 0;
}

int main(void)
{
	int i;
	device = 1;
	sdl.QueueAudio = queue;
	sdl.GetQueuedAudioSize = queued_size;
	clock_rate = 1000000;
	level = 1;
	dc = (int64_t)AMPLITUDE * FILTER_SCALE;
	for (i = 1; i <= 2000; i++)
		sound_set_level(i & 1 ? 0 : 1, i * 500);
	flush_samples();
	assert(received == SAMPLE_RATE);
	assert(crossings >= 1998 && crossings <= 2000);
	render_until(2000000);
	flush_samples();
	assert(received == 2 * SAMPLE_RATE);
	assert(crossings <= 2001);
	expect_silence = 1;
	render_until(3000000);
	flush_samples();
	assert(nonzero == 0);
	expect_silence = 0;
	sound_set_level(0, 3000000);
	render_until(4000000);
	flush_samples();
	expect_silence = 1;
	render_until(5000000);
	flush_samples();
	assert(nonzero == 0);
	puts("SDL sound sampling tests passed");
	return 0;
}
