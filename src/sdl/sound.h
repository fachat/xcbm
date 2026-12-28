#ifndef XCBM_SDL_SOUND_H
#define XCBM_SDL_SOUND_H

/* The clock and transitions are expressed in VIA clock cycles. */
int sound_init(alarm_context_t *clock, unsigned int cycles_per_second);
void sound_set_level(uchar level, CLOCK clock);
void sound_cleanup(void);

/* Switch the output on or off, before sound_init() or while the emulation runs.
   When it is off, the audio device is not opened at all, i.e. free for others.
   Returns -1 if there is no audio device */
int sound_set_enabled(int on);

/* true if there is an open audio device */
int sound_is_open(void);

#endif
