
#include <stdio.h>
#include <ctype.h>
#include <string.h>

#include "log.h"
#include "types.h"
#include "alarm.h"
#include "bus.h"
#include "cpu.h"
#include "mem.h"
#include "ccurses.h"
#include "stop.h"

#include "keys.h"
#include "config.h"


int timer;

#define	NUM_ROWS	16

uchar prb[NUM_ROWS];

// single key press definition - when what row is selected,
// which cols should be set
typedef struct {
	uchar 	row;
	uchar	col;
} keys;

// definition of the keys to use for the host key
// cnt = number of simultanous key presses
// keys[] is the list of keys to be pressed
typedef struct { 
	int 	cnt;
	keys	k[4];	
} keytab;

// extended key map
// contains the host key, plus the keytab entry
// to be searched for non-standard characters
typedef struct {
	int key;
	keytab 	k;
} xkeytab;

// number of extended key map entries
#define	ANZXKEYS	21	

// extended keymap entry
xkeytab xkeys[];
// key table - 128 entries, addressed by index
keytab ktab[];

extern keytab stop;

/*
 * A scan of the matrix takes up to about 2 ms, and must not see any changes: a key in one of the
 * first rows could otherwise be combined with the shift key as it is after the change. E.g. "!"
 * with the host Shift still held would become a shifted "!". So, key_read_cols() works on
 * a copy, which is only updated when this time has passed since the last update.
 */
#define KEY_SCAN_TIME 4000
static uchar scanned[NUM_ROWS];
/* the same, but with the keys up that are just repeated, see key_host_repeat() */
static uchar prb_repeat[NUM_ROWS], scanned_repeat[NUM_ROWS];
static int scan_row;		/* last row of a scan that started with row 0, or -1 */
static CLOCK scan_start;
static int scan_valid;
static alarm_context_t *key_context;

#define HOST_KEYS 512
#define HOST_TEXT_SLOT (HOST_KEYS - 1)
#define HOST_TEXT_CAPACITY 128
#define TERMINAL_QUEUE_CAPACITY 128
#define TERMINAL_REPEAT_BACKLOG 3

static struct {
	keytab *key;
	int seen, released;
	int digit_shift;
	int id;			/* character or KEY_HOST_* */
	int repeat;		/* REPEAT_* */
} host_keys[HOST_KEYS];
static keytab *terminal_key;
static keytab host_shift_left, host_shift_right;
static struct { int key, shifted, repeat_slot, hold_slot; } text_queue[HOST_TEXT_CAPACITY];
static unsigned int text_head, text_count;
static int text_active;
static int text_repeat_slot;
static int text_hold_slot;

/*
 * Host keys with a character that are held down. Such a character is first typed like any
 * other text, so none is lost when they come fast. Then the PET key stays down in the slot of
 * the host key, e.g. for games that read the matrix.
 * While typing fast, the next key is often pressed before the last one is released. The PET
 * ROMs only handle one key at a time, so a new key hides those that were only pressed just
 * before. Those that are down for longer are not affected, e.g. to move and fire.
 */
#define TYPING_TIME 200000
static struct {
	int down;
	int hidden;
	CLOCK since;
} held[HOST_KEYS];
static int terminal_queue[TERMINAL_QUEUE_CAPACITY];
static unsigned int terminal_count;
static int terminal_repeat_key, terminal_repeat_active, terminal_idle_ticks;

/* repeat of a host key: it has to go up for some time, and is down again after this */
enum { REPEAT_NONE, REPEAT_WANTED, REPEAT_UP };
static int repeat_mode = KEY_REPEAT_OFF;

static int is_up(int slot, int repeat) {
	return held[slot].hidden || (repeat && host_keys[slot].repeat == REPEAT_UP);
}

static void build_matrix(uchar *prb, int repeat) {
	int i, j, digit = 0, shifted = 0;
	memset(prb, 0xff, NUM_ROWS);
	if (terminal_key) {
		for (j = 0; j < terminal_key->cnt; j++)
			prb[terminal_key->k[j].row] &= terminal_key->k[j].col;
	}
	for (i = 0; i < HOST_KEYS; i++) {
		if (host_keys[i].key && host_keys[i].digit_shift && !is_up(i, repeat)) {
			digit = 1;
			if (host_keys[i].digit_shift == 2) shifted = 1;
		}
	}
	for (i = 0; i < HOST_KEYS; i++) {
		keytab *k = host_keys[i].key;
		if (is_up(i, repeat))
			continue;
		if (digit && (k == &host_shift_left || k == &host_shift_right))
			continue;
		if (k)
			for (j = 0; j < k->cnt; j++)
				prb[k->k[j].row] &= k->k[j].col;
	}
	/* shifted digits use the left shift key: the boot menu takes the
	   right shift key as a hint for another keyboard type */
	if (shifted)
		for (j = 0; j < host_shift_left.cnt; j++)
			prb[host_shift_left.k[j].row] &= host_shift_left.k[j].col;
}

static void update_matrix(void) {
	build_matrix(prb, 0);
	build_matrix(prb_repeat, 1);
}

void key_host_event(int slot, int key, int pressed) {
	int curses_key = 0, i;
	keytab *k = NULL;
	if (slot < 0 || slot >= HOST_KEYS) return;
	held[slot].down = held[slot].hidden = 0;
	if (!pressed) {
		if (host_keys[slot].seen) host_keys[slot].key = NULL;
		else host_keys[slot].released = 1;
		update_matrix();
		return;
	}
	if (host_keys[slot].key && !host_keys[slot].released) return;
	if (key >= 0 && key < 128) k = &ktab[key];
	switch (key) {
	case KEY_HOST_UP: curses_key = KEY_UP; break;
	case KEY_HOST_DOWN: curses_key = KEY_DOWN; break;
	case KEY_HOST_LEFT: curses_key = KEY_LEFT; break;
	case KEY_HOST_RIGHT: curses_key = KEY_RIGHT; break;
	case KEY_HOST_HOME: curses_key = KEY_HOME; break;
	case KEY_HOST_BACKSPACE: curses_key = KEY_BACKSPACE; break;
	case KEY_HOST_INSERT: curses_key = KEY_IC; break;
	case KEY_HOST_DELETE: curses_key = KEY_DC; break;
	case KEY_HOST_STOP: k = &stop; break;
	case KEY_HOST_SHIFT_LEFT: k = &host_shift_left; break;
	case KEY_HOST_SHIFT_RIGHT: k = &host_shift_right; break;
	}
	if (curses_key)
		for (i = 0; i < ANZXKEYS; i++)
			if (xkeys[i].key == curses_key) {
				k = &xkeys[i].k;
				break;
			}
	host_keys[slot].key = k;
	host_keys[slot].seen = host_keys[slot].released = 0;
	host_keys[slot].digit_shift = 0;
	host_keys[slot].id = key;
	host_keys[slot].repeat = REPEAT_NONE;
	update_matrix();
}

void key_host_digit_event(int slot, int key, int shifted, int pressed) {
	if (slot < 0 || slot >= HOST_KEYS) return;
	if (!pressed) {
		key_host_event(slot, key, 0);
		return;
	}
	if (key < 0 || key >= 128) return;
	if (!host_keys[slot].key || host_keys[slot].released)
		key_host_event(slot, key, 1);
	else
		host_keys[slot].key = &ktab[key];
	host_keys[slot].digit_shift = shifted ? 2 : 1;
	update_matrix();
}

void key_host_release_all(void) {
	memset(host_keys, 0, sizeof(host_keys));
	memset(held, 0, sizeof(held));
	text_head = text_count = text_active = 0;
	update_matrix();
}

static void enqueue_host_text(int key, int shifted, int repeat_slot, int hold_slot) {
	unsigned int tail;
	unsigned int i;
	if (key < 128 && ktab[key].cnt == 0) {
		logout(0, "SDL keyboard: ASCII character %d is not mapped", key);
		return;
	}
	if (repeat_slot >= 0) {
		for (i = 0; i < text_count; i++)
			if (text_queue[(text_head + i) % HOST_TEXT_CAPACITY].repeat_slot == repeat_slot)
				return;
	}
	if (text_count == HOST_TEXT_CAPACITY) {
		logout(0, "SDL keyboard text queue is full");
		return;
	}
	tail = (text_head + text_count) % HOST_TEXT_CAPACITY;
	text_queue[tail].key = key;
	text_queue[tail].shifted = shifted;
	text_queue[tail].repeat_slot = repeat_slot;
	text_queue[tail].hold_slot = hold_slot;
	text_count++;
}

static int is_text(int key) {
	return key >= 32 && key <= 126;
}

void key_host_text(int key, int shifted) {
	if (!is_text(key)) return;
	enqueue_host_text(key, shifted, -1, -1);
}

static CLOCK key_clock(void) {
	return key_context ? key_context->clk : 0;
}

static void enqueue_held(int key, int shifted, int slot) {
	held[slot].down = 1;
	held[slot].hidden = 0;
	held[slot].since = key_clock();
	enqueue_host_text(key, shifted, -1, slot);
}

void key_host_press(int slot, int key) {
	if (slot < 0 || slot >= HOST_TEXT_SLOT) return;
	if (text_count || text_active) enqueue_held(key, 0, slot);
	else key_host_event(slot, key, 1);
}

void key_host_text_hold(int key, int shifted, int slot) {
	if (!is_text(key)) return;
	if (slot < 0 || slot >= HOST_TEXT_SLOT) {
		key_host_text(key, shifted);
		return;
	}
	enqueue_held(key, shifted, slot);
}

int key_host_is_held(int slot) {
	return slot >= 0 && slot < HOST_KEYS && held[slot].down;
}

/* hide the held keys for a new one, or show them again when they are held for longer */
static void update_held(int new_key) {
	int i;
	CLOCK now = key_clock();
	for (i = 0; i < HOST_KEYS; i++) {
		if (!held[i].down) continue;
		if (now - held[i].since >= TYPING_TIME) held[i].hidden = 0;
		else if (new_key) held[i].hidden = 1;
	}
}

/* the character has been typed, but the host key is still down */
static void hold_text_key(int slot) {
	host_keys[slot] = host_keys[HOST_TEXT_SLOT];
	host_keys[slot].seen = 1;
	host_keys[slot].released = 0;
}

void key_host_text_repeat(int key, int shifted, int slot) {
	if (!is_text(key) || repeat_mode != KEY_REPEAT_ALL) return;
	enqueue_host_text(key, shifted, slot, -1);
}

void key_set_repeat(int mode) {
	repeat_mode = mode;
}

void key_host_repeat(int slot) {
	int id;
	if (slot < 0 || slot >= HOST_TEXT_SLOT || !host_keys[slot].key) return;
	if (host_keys[slot].released || host_keys[slot].repeat != REPEAT_NONE) return;
	id = host_keys[slot].id;
	if (id == KEY_HOST_SHIFT_LEFT || id == KEY_HOST_SHIFT_RIGHT) return;
	if (repeat_mode == KEY_REPEAT_ALL ||
	    (repeat_mode == KEY_REPEAT_CURSOR && id >= KEY_HOST_UP && id <= KEY_HOST_RIGHT))
		host_keys[slot].repeat = REPEAT_WANTED;
}

/* each state is there for one interval, so that the scan of the ROM sees it */
static void update_repeat(void) {
	int i;
	for (i = 0; i < HOST_KEYS; i++)
		host_keys[i].repeat = host_keys[i].repeat == REPEAT_WANTED ? REPEAT_UP : REPEAT_NONE;
}

void key_host_cancel_repeat(int slot) {
	unsigned int i, kept = 0;
	for (i = 0; i < text_count; i++) {
		unsigned int from = (text_head + i) % HOST_TEXT_CAPACITY;
		if (text_queue[from].repeat_slot != slot) {
			unsigned int to = (text_head + kept++) % HOST_TEXT_CAPACITY;
			text_queue[to] = text_queue[from];
		}
	}
	text_count = kept;
	if (text_active && text_repeat_slot == slot) {
		host_keys[HOST_TEXT_SLOT].key = NULL;
		text_active = 0;
		update_matrix();
	}
}

static void terminal_enqueue(int key) {
	if (terminal_repeat_active && key != terminal_repeat_key) {
		while (terminal_count && terminal_queue[terminal_count - 1] == terminal_repeat_key)
			terminal_count--;
		terminal_repeat_active = 0;
	}
	if (terminal_count >= TERMINAL_REPEAT_BACKLOG &&
	    terminal_queue[terminal_count - 1] == key &&
	    terminal_queue[terminal_count - 2] == key &&
	    terminal_queue[terminal_count - 3] == key) {
		terminal_repeat_key = key;
		terminal_repeat_active = 1;
		return;
	}
	if (terminal_count == TERMINAL_QUEUE_CAPACITY) {
		logout(0, "terminal keyboard queue is full");
		return;
	}
	terminal_queue[terminal_count++] = key;
}

static int terminal_next(void) {
	int key, got_input = 0;
	unsigned int n = 0;
	while (n++ < TERMINAL_QUEUE_CAPACITY && (key = esc_getch()) != ERR) {
		got_input = 1;
		terminal_enqueue(key);
	}
	if (got_input) {
		terminal_idle_ticks = 0;
	} else if (terminal_repeat_active && ++terminal_idle_ticks >= 2) {
		while (terminal_count && terminal_queue[terminal_count - 1] == terminal_repeat_key)
			terminal_count--;
		terminal_repeat_active = 0;
	}
	if (terminal_key || !terminal_count) return ERR;
	key = terminal_queue[0];
	memmove(terminal_queue, terminal_queue + 1, --terminal_count * sizeof(*terminal_queue));
	return key;
}

void key_exit(void);
void key_irq(scnt);

static int (*menu_digits)(void);

void key_set_menu_digits(int (*active)(void)) {
	menu_digits = active;
}

int key_menu_digits(void) {
	return menu_digits && menu_digits();
}

/*
 * Terminal input only gives characters: map the shifted digits of the
 * US and German layouts for the boot menu options 1, 2, 4, 6 and 8
 * (they do not overlap there) to PET shift + digit.
 */
static keytab *menu_digit_key(int key) {
	static const char sym[] = "!@\"$^&*(";
	static const char dig[] = "12244668";
	static keytab k;
	const char *p;
	int j;
	if (key <= 0 || key >= 128 || !(p = strchr(sym, key))) return NULL;
	k = ktab[(int) dig[p - sym]];
	for (j = 0; j < host_shift_left.cnt && k.cnt < 4; j++)
		k.k[k.cnt++] = host_shift_left.k[j];
	return &k;
}


uchar key_read_cols(uchar row) {
	CLOCK now = key_clock();

	if (!scan_valid || now < scan_start || now - scan_start >= KEY_SCAN_TIME) {
		memcpy(scanned, prb, sizeof(scanned));
		memcpy(scanned_repeat, prb_repeat, sizeof(scanned_repeat));
		scan_start = now;
		scan_valid = 1;
	}
	/* Only a scan of the matrix from row 0, like in the ROMs, sees the repeat of a key. For
	   a game that just reads the row it needs, the key stays down */
	if (row == 0) scan_row = 0;
	else if (scan_row >= 0 && row == scan_row + 1) scan_row = row;
	else if (row != scan_row) scan_row = -1;
	return scan_row >= 0 ? scanned_repeat[row] : scanned[row];
}

static int (*char_hook)(int key);

void key_set_char_hook(int (*hook)(int key)) {
	char_hook = hook;
}

void key_irq(scnt adr) {

	chtype key;
	keytab *k = NULL;
	scnt i;	

	//logout(0, "checking for key");

	// do we have a character in curses?
	if ((key=terminal_next())!=ERR) {	 	/* read a char */

		logout(0, "get key %d (%c)", key, key <= 255 && isprint((unsigned char)key) ? key : '.');

		if (char_hook && char_hook(key)) {
			// handled e.g. by the USB keyboard
		} else
		if(key<128) {
			// standard chars 0-127
			k=&ktab[key];
			if (key_menu_digits()) {
				keytab *m = menu_digit_key(key);
				if (m) k = m;
			}
		} else 
		if(key>255) {
			// evaluate extended char table
			for(i=0;i<ANZXKEYS;i++) {
				if(xkeys[i].key==key) {
					k=&(xkeys[i].k);
					break;
				}
			}
		}
	}

	// Stop overrides key
	if (stop_ack_flag() && !(char_hook && char_hook(3))) {
		k = &stop;
	}

	terminal_key = k;
	for (i = 0; i < HOST_KEYS; i++) {
		if (host_keys[i].released && host_keys[i].seen)
			host_keys[i].key = NULL;
		else if (host_keys[i].key)
			host_keys[i].seen = 1;
	}
	update_held(0);
	update_repeat();
	if (text_active) {
		if (key_host_is_held(text_hold_slot)) hold_text_key(text_hold_slot);
		host_keys[HOST_TEXT_SLOT].key = NULL;
		text_active = 0;
	} else if (text_count) {
		update_held(1);
		text_hold_slot = text_queue[text_head].hold_slot;
		if (text_hold_slot >= 0) held[text_hold_slot].hidden = 0;
		text_repeat_slot = text_queue[text_head].repeat_slot;
		if (is_text(text_queue[text_head].key))
			key_host_digit_event(HOST_TEXT_SLOT, text_queue[text_head].key,
				text_queue[text_head].shifted, 1);
		else
			key_host_event(HOST_TEXT_SLOT, text_queue[text_head].key, 1);
		text_head = (text_head + 1) % HOST_TEXT_CAPACITY;
		text_count--;
		text_active = 1;
	}
	update_matrix();
}

void key_alarm_cb(struct alarm_s *alarm, CLOCK current) {

	key_irq(0);

	set_alarm_clock_plus(alarm, KEY_INTERVAL);
}

static alarm_t key_alarm = {
	"keyboard",
	NULL,
	key_alarm_cb,
	0,
	NULL,
	CLOCK_MAX
};

void key_init(BUS *bus) {
	int i;
	
	for(i=0;i<NUM_ROWS;i++) { 
		prb[i]=0xff; 
		prb_repeat[i]=0xff;
	}
	memset(host_keys, 0, sizeof(host_keys));
	memset(held, 0, sizeof(held));
	terminal_key = NULL;
	text_head = text_count = text_active = 0;
	terminal_count = terminal_repeat_active = terminal_idle_ticks = 0;

	key_context = &bus->actx;
	scan_valid = 0;
	scan_row = -1;
	alarm_register(&bus->actx, &key_alarm);
	set_alarm_clock(&key_alarm, 0);
}


#define	FREE	{ 0,0 }

#define	K_1	{ 6,	0xbf }
#define ARROWL	{ 0,	0xdf }
//#define	CTRL	{ 0x80,	0xfb }
#define	K_2	{ 7,	0xbf }
#define	SPC	{ 9,	0xfb }
//#define	CBM	{ 0x80, 0xdf }
#define	K_Q	{ 2,	0xfe }
#define	STP	{ 9, 	0xef }

//#define	POUND	{ 0x40,	0xfe }
#define	BACKSLASH { 1,	0xf7 }
#define	ASTER	{ 5, 	0x7f }
#define	SEMIC	{ 6, 	0xef }
#define	HOME	{ 0,	0xbf }
#define	SHIFTR	{ 8,	0xdf }
#define	EQUAL	{ 9, 	0x7f }
//#define POWER	{ 5, 	0x7f }
#define	DIVIDE	{ 3,	0x7f }

#define	ADD	{ 7, 	0x7f }
#define	K_P	{ 3,	0xef }
#define	K_L	{ 4,	0xef }
#define	DASH	{ 8,	0x7f }
#define	DOT	{ 9, 	0xbf }
#define	COLON	{ 5, 	0xef }
#define	AT	{ 8, 	0xfd }
#define	COMMA	{ 7, 	0xf7 }

#define	HASH	{ 0, 	0xfd }
#define	EXCL	{ 0, 	0xfe }
#define	QUOTE	{ 1, 	0xfe }
#define	DOLLAR	{ 1, 	0xfd }
#define	PERCENT	{ 0, 	0xfb }
#define	AMP	{ 0, 	0xf7 }
#define	SQUOTE	{ 1, 	0xfb }
#define	BROPEN	{ 0, 	0xef }
#define	BRCLOSE	{ 1, 	0xef }
#define	UPARR	{ 2, 	0xdf }
#define	LESS	{ 9, 	0xf7 }
#define	MORE	{ 8, 	0xef }
#define	QUEST	{ 7, 	0xef }

#define	K_9	{ 2,	0x7f }
#define	K_I	{ 3,	0xf7 }
#define	K_J	{ 4,	0xf7 }
#define	K_0	{ 8,	0xbf }
#define	K_M	{ 6,	0xf7 }
#define	K_K	{ 5,	0xf7 }
#define	K_O	{ 2,	0xef }
#define	K_N	{ 7,	0xfb }

#define	K_7	{ 2,	0xbf }
#define	K_Y	{ 3,	0xfb }
#define	K_G	{ 4,	0xfb }
#define	K_8	{ 3,	0xbf }
#define	K_B	{ 6,	0xfb }
#define	K_H	{ 5,	0xfb }
#define	K_U	{ 2,	0xf7 }
#define	K_V	{ 7,	0xfd }

#define	K_5	{ 5,	0xbf }
#define	K_R	{ 3,	0xfd }
#define	K_D	{ 4,	0xfd }
#define	K_6	{ 4,	0x7f }
#define	K_C	{ 6,	0xfd }
#define	K_F	{ 5,	0xfd }
#define	K_T	{ 2,	0xfb }
#define	K_X	{ 7,	0xfe }

#define	K_3	{ 6,	0x7f }
#define	K_W	{ 3,	0xfe }
#define	K_A	{ 4, 	0xfe }
#define	K_4	{ 4,	0xbf }
#define	K_Z	{ 6,	0xfe }
#define	K_S	{ 5,	0xfe }
#define	K_E	{ 2,	0xfd }
#define	SHIFTL	{ 8,	0xfe }

#define	DEL	{ 1,	0x7f }
#define	CR	{ 6, 	0xdf }
#define	CRSRR	{ 0,	0x7f }
//#define	K_F7	{ 0x01,	0xf7 }
//#define	K_F1	{ 0x01,	0xef }
//#define	K_F3	{ 0x01,	0xdf }
//#define	K_F5	{ 0x01,	0xbf }
#define	CRSRD	{ 1,	0xbf }

static keytab host_shift_left = { 1, { SHIFTL } };
static keytab host_shift_right = { 1, { SHIFTR } };
keytab stop = { 1, { STP } };

keytab ktab[128] = {
/* ^@	*/ { 0 }, //2,	{ CTRL, AT }},
/* ^A	*/ { 0 }, //2, { CTRL, K_A }},
/* ^B	*/ { 0 }, //2, { CTRL, K_B }},
/* ^C	*/ { 0 }, //2, { CTRL, K_C }},
/* ^D 	*/ { 1, { STP } }, //2, { CTRL, K_D }}, // replacement for STOP
/* ^E 	*/ { 0 }, //2, { CTRL, K_E }},
/* ^F	*/ { 0 }, //2, { CTRL, K_F }},
/* ^G	*/ { 0 }, //2, { CTRL, K_G }},
/* ^H	*/ { 0 }, //2, { CTRL, K_H }},
/* ^I	*/ { 0 }, //2, { CTRL, K_I }},
/* ^J	*/ { 1, { CR }}, 	/*{ 2, { CTRL, K_J }},*/
/* ^K	*/ { 0 }, //2, { CTRL, K_K }},
/* ^L	*/ { 0 }, //2, { CTRL, K_L }},
/* ^M	*/ { 1, { CR }},	//{ 0 }, //2, { CTRL, K_M }},
/* ^N	*/ { 0 }, //2, { CTRL, K_N }},
/* ^O	*/ { 0 }, //2, { CTRL, K_O }},
/* ^P	*/ { 0 }, //2, { CTRL, K_P }},
/* ^Q	*/ { 0 }, //2, { CTRL, K_Q }},
/* ^R	*/ { 0 }, //2, { CTRL, K_R }},
/* ^S	*/ { 0 }, //2, { CTRL, K_S }},
/* ^T	*/ { 0 }, //2, { CTRL, K_T }},
/* ^U	*/ { 0 }, //2, { CTRL, K_U }},
/* ^V	*/ { 0 }, //2, { CTRL, K_V }},
/* ^W	*/ { 0 }, //2, { CTRL, K_W }},
/* ^X	*/ { 0 }, //2, { CTRL, K_X }},
/* ^Y	*/ { 0 }, //2, { CTRL, K_Y }},
/* ^Z	*/ { 0 }, //2, { CTRL, K_Z }},

/* 0x1b	*/ { 0 }, //2, { CTRL, COLON }},
/* 0x1c	*/ { 0 }, //2, { CTRL, K_3 }},
/* 0x1d	*/ { 1, { CRSRR }},
/* 0x1e	*/ { 0 }, //2, { CTRL, K_6 }},
/* 0x1f	*/ { 0 }, //2, { CTRL, K_7 }},

/* ' ' 	*/ { 1, { SPC }},
/* '!'	*/ { 1, { EXCL }},
/* '"'	*/ { 1, { QUOTE }},
/* '#' 	*/ { 1, { HASH }},
/* '$' 	*/ { 1, { DOLLAR }},
/* '%'	*/ { 1, { PERCENT }},
/* '&'	*/ { 1, { AMP }},
/* ''	*/ { 1, { SQUOTE }},
/* '(' 	*/ { 1, { BROPEN }},
/* ')'	*/ { 1, { BRCLOSE }},
/* '*'	*/ { 1, { ASTER }},
/* '+'	*/ { 1, { ADD }},
/* ','	*/ { 1, { COMMA }},
/* '-'	*/ { 1, { DASH }}, 
/* '.'	*/ { 1, { DOT }},
/* '/' 	*/ { 1, { DIVIDE }},
/* 0	*/ { 1, { K_0 }},
/* 1	*/ { 1, { K_1 }},
/* 2	*/ { 1, { K_2 }},
/* 3	*/ { 1, { K_3 }},
/* 4	*/ { 1, { K_4 }},
/* 5 	*/ { 1, { K_5 }},
/* 6 	*/ { 1, { K_6 }},
/* 7	*/ { 1, { K_7 }},
/* 8	*/ { 1, { K_8 }},
/* 9	*/ { 1, { K_9 }},
/* ':'	*/ { 1, { COLON }},
/* ';'	*/ { 1, { SEMIC }},
/* '<'	*/ { 1, { LESS }},
/* '=' 	*/ { 1, { EQUAL }},
/* '>'	*/ { 1, { MORE }},
/* '?'	*/ { 1, { QUEST }},

/* '@'	*/ { 1, { AT }},
/* A	*/ { 2, { SHIFTR , K_A }},
/* A	*/ { 2, { SHIFTR , K_B }},
/* A	*/ { 2, { SHIFTR , K_C }},
/* A	*/ { 2, { SHIFTR , K_D }},
/* A	*/ { 2, { SHIFTR , K_E }},
/* A	*/ { 2, { SHIFTR , K_F }},
/* A	*/ { 2, { SHIFTR , K_G }},
/* A	*/ { 2, { SHIFTR , K_H }},
/* A	*/ { 2, { SHIFTR , K_I }},
/* A	*/ { 2, { SHIFTR , K_J }},
/* A	*/ { 2, { SHIFTR , K_K }},
/* A	*/ { 2, { SHIFTR , K_L }},
/* A	*/ { 2, { SHIFTR , K_M }},
/* A	*/ { 2, { SHIFTR , K_N }},
/* A	*/ { 2, { SHIFTR , K_O }},
/* A	*/ { 2, { SHIFTR , K_P }},
/* A	*/ { 2, { SHIFTR , K_Q }},
/* A	*/ { 2, { SHIFTR , K_R }},
/* A	*/ { 2, { SHIFTR , K_S }},
/* A	*/ { 2, { SHIFTR , K_T }},
/* A	*/ { 2, { SHIFTR , K_U }},
/* A	*/ { 2, { SHIFTR , K_V }},
/* A	*/ { 2, { SHIFTR , K_W }},
/* A	*/ { 2, { SHIFTR , K_X }},
/* A	*/ { 2, { SHIFTR , K_Y }},
/* A	*/ { 2, { SHIFTR , K_Z }},

/* '['	*/ { 2, { SHIFTR, COLON }},
/* '\'	*/ { 1, { BACKSLASH }},
/* ']'	*/ { 2, { SHIFTR, SEMIC }},
/* '^'	*/ { 1, { UPARR }},
/* '_'	*/ { 1, { ARROWL }},

/* '§'	*/ { 0 }, 
/* A	*/ { 1, { K_A }},
/* A	*/ { 1, { K_B }},
/* A	*/ { 1, { K_C }},
/* A	*/ { 1, { K_D }},
/* A	*/ { 1, { K_E }},
/* A	*/ { 1, { K_F }},
/* A	*/ { 1, { K_G }},
/* A	*/ { 1, { K_H }},
/* A	*/ { 1, { K_I }},
/* A	*/ { 1, { K_J }},
/* A	*/ { 1, { K_K }},
/* A	*/ { 1, { K_L }},
/* A	*/ { 1, { K_M }},
/* A	*/ { 1, { K_N }},
/* A	*/ { 1, { K_O }},
/* A	*/ { 1, { K_P }},
/* A	*/ { 1, { K_Q }},
/* A	*/ { 1, { K_R }},
/* A	*/ { 1, { K_S }},
/* A	*/ { 1, { K_T }},
/* A	*/ { 1, { K_U }},
/* A	*/ { 1, { K_V }},
/* A	*/ { 1, { K_W }},
/* A	*/ { 1, { K_X }},
/* A	*/ { 1, { K_Y }},
/* A	*/ { 1, { K_Z }},

/* '{'	*/ { 0 },
/* '|'	*/ { 0 },
/* '}'	*/ { 0 },
/* '~'	*/ { 2, { SHIFTR, UPARR }},
/* 0x7f */ { 0 }
};


xkeytab xkeys[ANZXKEYS] = {
	{ KEY_UP, 	{ 2, { SHIFTL, CRSRD }}},
	{ KEY_DOWN,	{ 1, { CRSRD }}},
	{ KEY_LEFT,	{ 2, { SHIFTL, CRSRR }}},
	{ KEY_RIGHT,	{ 1, { CRSRR }}},
//	{ KEY_F(1),	{ 1, { K_F1 }}},
//	{ KEY_F(2),	{ 2, { K_F1, SHIFTL }}},
//	{ KEY_F(3),	{ 1, { K_F3 }}},
//	{ KEY_F(4),	{ 2, { K_F3, SHIFTL }}},
//	{ KEY_F(5),	{ 1, { K_F5 }}},
//	{ KEY_F(6),	{ 2, { K_F5, SHIFTL }}},
//	{ KEY_F(7),	{ 1, { K_F7 }}},
//	{ KEY_F(8),	{ 2, { K_F7, SHIFTL }}},
	{ KEY_HOME,	{ 1, { HOME }}},
	{ KEY_SHOME,	{ 2, { SHIFTR, HOME }}},
	{ KEY_CLEAR,	{ 2, { SHIFTL, HOME }}},
	{ KEY_BACKSPACE,{ 1, { DEL }}},
	{ KEY_IC,	{ 2, { SHIFTL, DEL }}},
	{ KEY_DC,	{ 1, { DEL }}},
	{ KEY_ENTER,	{ 1, { CR }}},
	{ KEY_RESET,	{ 1, { STP }}},
	{ KEY_END,	{ 1, { STP }}},
};
	
