#ifndef SDLMENU_H
#define SDLMENU_H

/*
 * Show the emulator menu (see menu.h) in the display window as well, and open
 * it with the escape key there. To be called after graphlib_init(); does
 * nothing if there is no display window.
 */
void sdlmenu_init(void);

/*
 * Register the option for full screen (-f). To be called before the options are evaluated
 */
void sdlmenu_config_init(void);

#endif
