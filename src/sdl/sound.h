#ifndef XCBM_SDL_SOUND_H
#define XCBM_SDL_SOUND_H

/* The clock and transitions are expressed in VIA clock cycles. */
int sound_init(alarm_context_t *clock, unsigned int cycles_per_second);
void sound_set_level(uchar level, CLOCK clock);
void sound_cleanup(void);

#endif
