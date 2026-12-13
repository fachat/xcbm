#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <curses.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "mem.h"
#include "config.h"
#include "video.h"
#include "petvideo.h"
#include "graphlib.h"

static graphlib_pixel_t framebuffer[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static config_t *options;
static int init_calls, polls, updates, key_callback, text_callback, no_sdl;

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
void config_register(config_t *config) { options = config; }
void io_set_vdrive(uchar value) { (void)value; }
int graphlib_init(void) { init_calls++; return no_sdl ? -1 : 0; }
void graphlib_cleanup(void) {}
graphlib_pixel_t *graphlib_get_framebuffer(void) { return framebuffer; }
int graphlib_poll_events(void) { polls++; return 0; }
void graphlib_update(void) { updates++; }
void graphlib_set_key_callback(graphlib_key_callback_t callback) { key_callback = callback != NULL; }
void graphlib_set_text_callback(graphlib_text_callback_t callback) { text_callback = callback != NULL; }
void upet_sdl_key_event(int keycode, int scancode, int pressed) {
	(void)keycode; (void)scancode; (void)pressed;
}
void upet_sdl_text_event(const char *text) { (void)text; }

int main(int argc, char **argv) {
	BUS bus;
	unsigned char vram[4096], rom[8192] = {0};
	char path[] = "/tmp/xcbm-chargen-XXXXXX";
	int fd;
	FILE *fp, *terminal;
	SCREEN *screen;
	unsigned int pixel = 88 * GRAPHLIB_WIDTH + 48;

	assert(argc == 2);
	fd = mkstemp(path);
	assert(fd >= 0);
	fp = fdopen(fd, "wb");
	assert(fp);
	rom[16] = 0x80;
	if (!strcmp(argv[1], "valid"))
		assert(fwrite(rom, 1, sizeof(rom), fp) == sizeof(rom));
	else if (!strcmp(argv[1], "invalid"))
		assert(fwrite(rom, 1, 17, fp) == 17);
	assert(fclose(fp) == 0);
	if (!strcmp(argv[1], "missing"))
		assert(unlink(path) == 0);
	no_sdl = !strcmp(argv[1], "unavailable");

	terminal = fopen("/dev/null", "w+");
	assert(terminal);
	screen = newterm("xterm", terminal, terminal);
	assert(screen);
	alarm_context_init(&bus.actx, "test");
	memset(vram, 1, sizeof(vram));
	vmem_set(vram, 4095);
	pet_video_config_init();
	assert(options && options[0].set_param(path) == 0);
	assert(video_init(&bus, 1000) == 0);
	assert(init_calls == 1);
	advance_clock(&bus.actx, 1);
	assert(polls == !no_sdl && updates == !no_sdl);
	assert(key_callback == !no_sdl && text_callback == !no_sdl);
	if (!no_sdl)
		assert(framebuffer[pixel] == (!strcmp(argv[1], "valid") ? GRAPHLIB_RGB(0, 255, 0) : 0));
	endwin();
	delscreen(screen);
	fclose(terminal);
	if (strcmp(argv[1], "missing"))
		assert(unlink(path) == 0);
	return 0;
}
