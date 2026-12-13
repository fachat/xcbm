#include <assert.h>
#include <string.h>

#include "crtc_render.h"

static graphlib_pixel_t pixels[GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT];
static unsigned char vram[4096], charset[4096];

int main(void)
{
	int regs[16] = {0};
	unsigned int left, top, offset;
	regs[1] = 2;
	regs[6] = 1;
	regs[9] = 7;
	regs[10] = 0x20;
	charset[16] = 0x81;
	charset[32] = 0x40;
	vram[4095] = 1;
	vram[0] = 2;
	crtc_render(pixels, vram, 4095, 4095, regs, charset, 0, 0);
	left = (GRAPHLIB_WIDTH - 16) / 2;
	top = (GRAPHLIB_HEIGHT - 16) / 2;
	offset = top * GRAPHLIB_WIDTH + left;
	assert(pixels[offset] == GRAPHLIB_RGB(0, 255, 0));
	assert(pixels[offset + 1] == 0);
	assert(pixels[offset + 7] == GRAPHLIB_RGB(0, 255, 0));
	assert(pixels[offset + 9] == GRAPHLIB_RGB(0, 255, 0));
	assert(pixels[offset + GRAPHLIB_WIDTH] == pixels[offset]);
	assert(pixels[offset - GRAPHLIB_WIDTH] == 0);

	regs[10] = 0;
	regs[11] = 0;
	regs[14] = 0x0f;
	regs[15] = 0xff;
	crtc_render(pixels, vram, 4095, 4095, regs, charset, 0, 0);
	assert(pixels[offset] == 0);
	assert(pixels[offset + 1] == GRAPHLIB_RGB(0, 255, 0));
	assert(pixels[offset + GRAPHLIB_WIDTH * 2] == 0);
	return 0;
}
