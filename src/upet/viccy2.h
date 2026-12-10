

/* Video fetches from the first 64K of media RAM. */
void viccy2_init(alarm_context_t *ctx, uchar *memory, int display_available);
void viccy2_set_control(uchar value);
void viccy2_set_charset(uchar value);

/* CRTC emulation */
void viccy2_wr(scnt, scnt);
scnt viccy2_rd(scnt);
scnt viccy2_peek(scnt);

