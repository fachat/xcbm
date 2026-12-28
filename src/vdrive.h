
int vdrive_init(void);
int vdrive_setdrive(int device, int drive, const char *pathname);

/* state of the drive LED. Returns VDRIVE_LED_NONE if there is no such unit */
#define	VDRIVE_LED_NONE		-1
#define	VDRIVE_LED_OFF		0
#define	VDRIVE_LED_ON		1	/* a file is open, or was since the last call */
#define	VDRIVE_LED_ERROR	2	/* error on the command channel, until it is read
					   or the next command */
int vdrive_get_led(int device);



