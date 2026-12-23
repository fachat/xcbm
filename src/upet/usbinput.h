#ifndef UPET_USBINPUT_H
#define UPET_USBINPUT_H

/*
 * Connect the emulated USB devices to the chip and to the host input.
 * To be called after usb_start(), key_init() and graphlib_init().
 */
void usb_input_init(BUS *bus, int have_display);

/* type a character of the terminal (or a curses key code). Returns 0 if the
   keys currently do not go to the USB keyboard */
int usb_input_char(int key);

/* events of the display window */
void usb_input_key_event(int keycode, int scancode, int pressed);
void usb_input_text_event(const char *text);
void usb_input_mouse_event(int type, int a, int b);

#endif
