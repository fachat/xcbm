#include <string.h>

#include "crtc_render.h"

void crtc_render(graphlib_pixel_t *pixels, const unsigned char *vram,
		 unsigned int mask, unsigned int base, const int *regs,
		 const unsigned char *charset, unsigned int frame,
		 unsigned int display_columns)
{
	unsigned int columns = display_columns ? display_columns : (regs[1] ? regs[1] : 80);
	unsigned int rows = regs[6] ? regs[6] : 25;
	unsigned int height = regs[9] ? (regs[9] & 31) + 1 : 8;
	unsigned int cursor = ((regs[14] & 0x3f) << 8) | regs[15];
	unsigned int y, x;
	int left, top;

	if (columns > GRAPHLIB_WIDTH / 8) columns = GRAPHLIB_WIDTH / 8;
	if (rows > GRAPHLIB_HEIGHT / 2 / height)
		rows = GRAPHLIB_HEIGHT / 2 / height;
	left = (GRAPHLIB_WIDTH - columns * 8) / 2;
	top = (GRAPHLIB_HEIGHT - rows * height * 2) / 2;
	memset(pixels, 0, GRAPHLIB_WIDTH * GRAPHLIB_HEIGHT);

	for (y = 0; y < rows * height; y++) {
		unsigned int row = y / height, line = y % height;
		for (x = 0; x < columns; x++) {
			unsigned int address = base + row * columns + x;
			unsigned int bits = line < 16 ? charset[vram[address & mask] * 16 + line] : 0;
			unsigned int mode = regs[10] & 0x60;
			unsigned int px;
			if ((address & 0x3fff) == cursor &&
			    line >= (unsigned int)(regs[10] & 31) &&
			    line <= (unsigned int)(regs[11] & 31) &&
			    mode != 0x20 &&
			    (mode == 0 || !(frame & (mode == 0x40 ? 16 : 32))))
				bits ^= 0xff;
			for (px = 0; px < 8; px++) {
				graphlib_pixel_t colour = (bits & (0x80 >> px)) ? GRAPHLIB_RGB(0, 255, 0) : 0;
				unsigned int offset = (top + y * 2) * GRAPHLIB_WIDTH + left + x * 8 + px;
				pixels[offset] = pixels[offset + GRAPHLIB_WIDTH] = colour;
			}
		}
	}
}
