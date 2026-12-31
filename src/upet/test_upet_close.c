#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <SDL2/SDL.h>

#include "types.h"
#include "log.h"
#include "alarm.h"
#include "graphlib.h"
#include "viccy2.h"

static int report_fd;
static uchar memory[65536];

char *logout_x(const char *file, int line, int level, char *format, ...) {
	(void)file; (void)line; (void)level; (void)format;
	return NULL;
}
void cpu_set_irq(scnt mask, uchar value) { (void)mask; (void)value; }
void mem_set_hsg(int flag) { (void)flag; }

static void report(char value) {
	if (write(report_fd, &value, 1) != 1) _exit(10);
}

static void terminal_cleanup(void) { report('T'); }
static void verify_graphlib_cleanup(void) {
	if (graphlib_get_framebuffer() != NULL) _exit(11);
	report('G');
}
static void key_callback(int key, int scan, int pressed) {
	(void)key;
	if (scan == -1 && !pressed) report('K');
}

static void test_close(Uint32 type) {
	int fds[2], status;
	char output[4] = {0};
	pid_t child;
	assert(pipe(fds) == 0);
	child = fork();
	assert(child >= 0);
	if (child == 0) {
		alarm_context_t ctx;
		SDL_Event event;
		close(fds[0]);
		report_fd = fds[1];
		assert(atexit(terminal_cleanup) == 0);
		assert(graphlib_init() == 0);
		assert(atexit(verify_graphlib_cleanup) == 0);
		assert(atexit(graphlib_cleanup) == 0);
		alarm_context_init(&ctx, "close test");
		viccy2_init(&ctx, memory, 1);
		advance_clock(&ctx, 20000);
		graphlib_set_key_callback(key_callback);

		memset(&event, 0, sizeof(event));
		event.type = type;
		if (type == SDL_WINDOWEVENT) event.window.event = SDL_WINDOWEVENT_CLOSE;
		assert(SDL_PushEvent(&event) == 1);
		advance_clock(&ctx, 20000);
		_exit(12);
	}
	close(fds[1]);
	{
		ssize_t n, used = 0;
		while ((n = read(fds[0], output + used, 3 - used)) > 0) {
			used += n;
			if (used == 3) break;
		}
		assert(used == 3);
	}
	close(fds[0]);
	assert(waitpid(child, &status, 0) == child);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		fprintf(stderr, "close event 0x%x child status 0x%x\n", (unsigned)type, status);
	assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	assert(memcmp(output, "KGT", 3) == 0);
}

int main(void) {
	test_close(SDL_QUIT);
	test_close(SDL_WINDOWEVENT);
	puts("SDL close tests passed");
	return 0;
}
