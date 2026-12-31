/**
 * graphlib.h - SDL2-based framebuffer display library
 *
 * Provides a 720x576 pixel framebuffer with 8-bit colour depth (RGB332).
 * The caller writes pixel data to the framebuffer and calls graphlib_update()
 * to display it.  The window is resizable and scales content dynamically.
 * Keyboard input is delivered via a registered callback.
 *
 * The library loads SDL2 at runtime via dlopen.  If SDL2 is not installed,
 * graphlib_init() prints a warning to stderr and returns -1 without aborting
 * the process, allowing the caller to fall back to an alternative display.
 */

#ifndef GRAPHLIB_H
#define GRAPHLIB_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Framebuffer dimensions */
#define GRAPHLIB_WIDTH  720
#define GRAPHLIB_HEIGHT 576

/** Number of rows used by a 720x480 (60 Hz) picture, see graphlib_set_height() */
#define GRAPHLIB_HEIGHT_60HZ 480

/**
 * Pixel format: RGB332 (8 bits per pixel)
 *   bits 7-5 : Red   (3 bits)
 *   bits 4-2 : Green (3 bits)
 *   bits 1-0 : Blue  (2 bits)
 */
typedef uint8_t graphlib_pixel_t;

/** Convenience macro to pack an RGB332 pixel */
#define GRAPHLIB_RGB(r, g, b) \
    ((graphlib_pixel_t)(((r) & 0xE0u) | (((g) & 0xE0u) >> 3) | (((b) & 0xC0u) >> 6)))

/**
 * Keyboard callback type.
 *
 * @param keycode  SDL virtual key code (SDL_Keycode)
 * @param scancode SDL physical scan code (SDL_Scancode)
 * @param pressed  1 when pressed, 2 for a host repeat, 0 when released
 * A scancode of -1 indicates that the window lost focus or is closing;
 * release any keys held by the window.
 * A scancode of -2 marks the end of an event polling batch.
 */
typedef void (*graphlib_key_callback_t)(int keycode, int scancode, int pressed);

/**
 * Commonly used key codes passed to the keyboard callback.
 * These match the corresponding SDL_Keycode values.
 */
/* SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_ESCAPE): scancode 41 | SDLK_SCANCODE_MASK */
#define GRAPHLIB_KEY_ESCAPE  0x40000029  /**< Escape key (= SDLK_ESCAPE) */

/**
 * Initialise the library and open the display window.
 *
 * Must be called before any other graphlib function.
 *
 * @return 0 on success, -1 on failure (error is printed to stderr).
 */
int graphlib_init(void);

/**
 * Switch to full screen, i.e. the whole screen without window borders, or back
 * to the window. Can be called before graphlib_init(), too; default is the
 * window. The window gets the size back that it had before.
 *
 * The window starts with twice the size of the framebuffer, or the largest
 * size that fits on the host screen.
 */
void graphlib_set_fullscreen(int on);

/** 1 if the display is full screen */
int graphlib_is_fullscreen(void);

/**
 * Return a pointer to the framebuffer.
 *
 * The framebuffer is laid out as GRAPHLIB_HEIGHT rows of GRAPHLIB_WIDTH
 * pixels in row-major order.  Pixel (x, y) is at index y*GRAPHLIB_WIDTH + x.
 *
 * The returned pointer is valid until graphlib_cleanup() is called.
 *
 * @return pointer to the framebuffer, or NULL if the library is not
 *         initialised.
 */
graphlib_pixel_t *graphlib_get_framebuffer(void);

/**
 * Push the current framebuffer contents to the display window.
 *
 * Call this after writing pixel data to make the changes visible.
 */
void graphlib_update(void);

/**
 * Process pending window and keyboard events.
 *
 * Must be called regularly (e.g. once per frame) from the application's
 * main loop.  Keyboard events are forwarded to the registered callback.
 *
 * @return 0 to continue, 1 when the user has requested to quit (close
 *         button or Alt+F4).
 */
int graphlib_poll_events(void);

/**
 * Register a callback to receive keyboard events.
 *
 * Pass NULL to unregister the current callback.
 *
 * @param cb  callback function, or NULL.
 */
void graphlib_set_key_callback(graphlib_key_callback_t cb);

/**
 * Call cb when Ctrl and the key with the given keycode are pressed (without
 * Alt). The registered callbacks do not see this key press.
 *
 * @param keycode  SDL virtual key code, i.e. lower case ASCII for letters
 */
void graphlib_set_hotkey(int keycode, void (*cb)(void));

/** Receive UTF-8 text committed by the host keyboard or input method. */
typedef void (*graphlib_text_callback_t)(const char *text);
void graphlib_set_text_callback(graphlib_text_callback_t cb);

/**
 * Send all keyboard input to the given callbacks instead of the registered
 * ones, which first get the "focus lost" event (scancode -1) to release their
 * keys. Mouse events are dropped. The hotkey still works.
 * With NULL, the input goes to the registered callbacks again.
 */
void graphlib_grab_input(graphlib_key_callback_t key, graphlib_text_callback_t text);

/**
 * Display the given pixels (same format as the framebuffer) instead of the
 * framebuffer, until called with NULL. Needs graphlib_update() to be shown.
 */
void graphlib_set_overlay(const graphlib_pixel_t *pixels);

/**
 * Only display the first rows of the framebuffer (or overlay). The window size
 * changes accordingly, so the scale stays the same. Can be called before
 * graphlib_init(), to set the size of the new window.
 *
 * @param height  1 to GRAPHLIB_HEIGHT (default)
 */
void graphlib_set_height(int height);

/** Number of rows that are displayed */
int graphlib_get_height(void);

/** Maximum height of the status bar */
#define GRAPHLIB_BAR_HEIGHT 20

/**
 * Display a status bar below the framebuffer. The window gets higher for it.
 *
 * @param pixels  GRAPHLIB_WIDTH x height pixels, or NULL to remove the bar.
 *                Changes are shown with the next graphlib_update().
 * @param height  up to GRAPHLIB_BAR_HEIGHT
 */
void graphlib_set_status_bar(const graphlib_pixel_t *pixels, int height);

/**
 * Mouse callback type.
 *
 * GRAPHLIB_MOUSE_MOVE:   a, b = relative movement in x and y
 * GRAPHLIB_MOUSE_BUTTON: a = button (1 left, 2 middle, 3 right), b = pressed
 * GRAPHLIB_MOUSE_WHEEL:  a, b = horizontal and vertical steps (up is positive)
 */
enum { GRAPHLIB_MOUSE_MOVE, GRAPHLIB_MOUSE_BUTTON, GRAPHLIB_MOUSE_WHEEL };
typedef void (*graphlib_mouse_callback_t)(int type, int a, int b);
void graphlib_set_mouse_callback(graphlib_mouse_callback_t cb);

/**
 * Capture the mouse: hide the pointer and only report relative movements,
 * without a limit by the window or the screen.
 *
 * @return 0 on success, -1 if not possible.
 */
int graphlib_capture_mouse(int capture);

/**
 * Clean up all resources and close the display window.
 *
 * After this call the framebuffer pointer obtained via
 * graphlib_get_framebuffer() is no longer valid.
 */
void graphlib_cleanup(void);

/**
 * Sleep for the specified number of milliseconds.
 *
 * Provides a portable delay without requiring the caller to depend on
 * SDL2 directly.
 *
 * @param ms  Duration in milliseconds.
 */
void graphlib_delay(unsigned int ms);

#ifdef __cplusplus
}
#endif

#endif /* GRAPHLIB_H */
