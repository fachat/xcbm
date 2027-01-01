

/* Video fetches from the first 64K of media RAM. */
void viccy2_init(alarm_context_t *ctx, uchar *memory, int display_available);
void viccy2_set_control(uchar value);
void viccy2_set_charset(uchar value);
/* HAL PCG-6500 on: the character set comes from this 8k block, not from r28 */
void viccy2_set_hal(int on, int block);
/* CPLD Micro-PET: only CRTC R9 and R12, no colour, 640x480 60 Hz */
void viccy2_set_cpld(int flag);
int viccy2_is_cpld(void);
/* frame rate of the current video mode in Hz (50 or 60) */
unsigned int viccy2_frame_rate(void);

/* Text screen (up to 25 rows of 90 columns) delivered once per frame. */
#define VICCY2_TEXT_ROWS 25
#define VICCY2_TEXT_COLS 90
typedef void (*viccy2_text_callback_t)(const uchar *cells);
void viccy2_set_text_callback(viccy2_text_callback_t cb);

/*
 * The vertical sync, also the screen interrupt of the PET. Called with 1 at its
 * start, and 0 at its end
 */
void viccy2_set_vsync_callback(void (*cb)(int active));

/*
 * Clock with the time of the current CPU access, in units of the video clock (54 MHz,
 * or 50 MHz for the CPLD), counted from 0 together with the alarm clock. Without
 * it, the alarm clock is used, with a resolution of only 27 pixels.
 */
void viccy2_set_clock(unsigned long long (*cb)(void));

/*
 * Is this address ($e8xx) a register of the video controller? $e880-$e88f always, and
 * up to $e8df with the memory mapped registers (R32 b6). See vid_sel in Top.vhd: these
 * accesses run at CPU speed, all others in the I/O area are CS/A bus accesses.
 */
int viccy2_is_selected(unsigned int addr);

/* bring the display up to the current time, before something changes that is displayed */
void viccy2_sync(void);

/* CRTC emulation */
void viccy2_wr(scnt, scnt);
scnt viccy2_rd(scnt);
scnt viccy2_peek(scnt);

