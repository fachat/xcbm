

//------------------------------------------------------

extern PIA pia1;
extern PIA pia2;
extern VIA via;

int piavia_init(BUS *bus);

// options for the sound output; to be called before the options are evaluated
void piavia_config_init(void);

// userport test fixture of the pet_viapia_tests (-H VIAPIATESTS)
void piavia_set_fixture(int flag);

// called with the levels of the user port pins PA0-7 when they change
// (e.g. the HAL PCG-6500 emulation of the Ultra-PET)
void piavia_set_pa_hook(void (*hook)(uchar pa));

// called with the levels of the user port pins PA0-7 when they change
// (e.g. the HAL PCG-6500 emulation of the Ultra-PET)
void piavia_set_pa_hook(void (*hook)(uchar pa));

