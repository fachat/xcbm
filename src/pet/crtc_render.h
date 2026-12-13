#ifndef CRTC_RENDER_H
#define CRTC_RENDER_H

#include "graphlib.h"

void crtc_render(graphlib_pixel_t *pixels, const unsigned char *vram,
		 unsigned int mask, unsigned int base, const int *regs,
		 const unsigned char *charset, unsigned int frame,
		 unsigned int display_columns);

#endif
