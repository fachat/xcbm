

/* Video fetches from the first 64K of media RAM. */
void viccy2_init(alarm_context_t *ctx, uchar *memory, int display_available);
void viccy2_set_control(uchar value);
void viccy2_set_charset(uchar value);
/* frame rate of the current video mode in Hz (50 or 60) */
unsigned int viccy2_frame_rate(void);

/* Text screen (up to 25 rows of 90 columns) delivered once per frame. */
#define VICCY2_TEXT_ROWS 25
#define VICCY2_TEXT_COLS 90
typedef void (*viccy2_text_callback_t)(const uchar *cells);
void viccy2_set_text_callback(viccy2_text_callback_t cb);

/* CRTC emulation */
void viccy2_wr(scnt, scnt);
scnt viccy2_rd(scnt);
scnt viccy2_peek(scnt);

