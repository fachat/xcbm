

//--------------------------------------
// emu

void key_init(BUS *bus);

/* Time in us that a key (and then no key) is in the matrix. Longer than the time between two
   keyboard scans, which is 20 ms at 50 Hz, so that each state is seen */
#define	KEY_INTERVAL	25000

// read the column value for the given row
uchar key_read_cols(uchar row);

/* Host key identifiers above ASCII; slots distinguish simultaneously held keys. */
enum {
	KEY_HOST_UP = 128, KEY_HOST_DOWN, KEY_HOST_LEFT, KEY_HOST_RIGHT,
	KEY_HOST_HOME, KEY_HOST_BACKSPACE, KEY_HOST_INSERT, KEY_HOST_DELETE,
	KEY_HOST_STOP, KEY_HOST_SHIFT_LEFT, KEY_HOST_SHIFT_RIGHT
};
void key_host_event(int slot, int key, int pressed);
/* Translate a host character, overriding host Shift for this key. */
void key_host_digit_event(int slot, int key, int shifted, int pressed);
void key_host_text(int key, int shifted);
/* The same, but the PET key stays down until key_host_event() releases the host key in this slot */
void key_host_text_hold(int key, int shifted, int slot);
int key_host_is_held(int slot);
/* Press a key without a character, e.g. RETURN or a cursor key: after the text that still waits */
void key_host_press(int slot, int key);
/*
 * Key repeat of the host, for the keys in the display window. Off: a key is just down until it is
 * released, and only the ROM or program can repeat it.
 */
enum { KEY_REPEAT_OFF, KEY_REPEAT_CURSOR, KEY_REPEAT_ALL };
void key_set_repeat(int mode);
/* the host repeats the key in this slot */
void key_host_repeat(int slot);
/* repeat a character of a key that is not known to be down */
void key_host_text_repeat(int key, int shifted, int slot);
void key_host_cancel_repeat(int slot);
void key_host_release_all(void);

/*
 * Boot menu digits: when the given function returns true (e.g. while the
 * Micro-PET boot menu runs), a shifted digit from the host is sent as PET
 * shift + digit instead of the shifted character (e.g. host Shift-8 gives
 * PET shift + 8, not "(" or "*"), as the boot menu reads the key matrix.
 */
void key_set_menu_digits(int (*active)(void));
int key_menu_digits(void);

/*
 * Set a function that gets the keys from the terminal first (3 for Ctrl-C).
 * It returns true if it has handled the key.
 */
void key_set_char_hook(int (*hook)(int key));

