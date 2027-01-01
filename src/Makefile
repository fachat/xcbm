XCBMLIB = ../bin


LIBS = -lc -lncurses -lm

all: xcbm64 xcbm8032 xcsa xupet


# Detect SDL2 development headers via pkg-config (optional).
# When found, the library is compiled with the real SDL2 types (HAVE_SDL2_HEADERS).
# At runtime the library always loads SDL2 dynamically via dlopen regardless.
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
ifneq ($(SDL_CFLAGS),)
LIB_CFLAGS_EXTRA := $(SDL_CFLAGS) -DHAVE_SDL2_HEADERS
else
LIB_CFLAGS_EXTRA :=
endif

CFLAGS = -g -finline-functions -Wall -pedantic -Wno-parentheses $(LIB_CFLAGS_EXTRA)

SDLINCLUDE=-Isdl

COMMOBJ = 	curses.o \
		log.o \
		timer.o \
		convert.o\
		devices.o \
		vdrive.o \
		mem.o \
		speed.o \
		config.o \
		menu.o \
		stop.o \

SDLOBJ =	sdl/graphlib.o sdl/sound.o sdl/sdlmenu.o

C64OBJ = 	c64/mem64.o \
		c64/emu64.o \
		c64/iec64.o \
		c64/c64io.o \
		c64/sound.o \
		c64/c64keys.o \
		c64/vicii.o \
		emu6502.o \
		asm6502.o \

PETOBJ = 	pet/petemu.o \
		pet/petmem.o \
		pet/petio.o \
		pet/petvideo.o \
		pet/petkeys.o \
		pia.o \
		via.o \
		parallel.o \
		pet/piavia.o \
		emu6502.o \
		asm6502.o \

UPETOBJ = 	upet/upetemu.o \
		upet/upetmem.o \
		upet/upetio.o \
		upet/upetvideo.o \
		upet/viccy2.o \
		upet/hsg.o \
		upet/hal.o \
		ef936x.o \
		upet/sdlkeys.o \
		upet/ctrl.o \
		upet/serial.o \
		upet/i2c.o \
		pca9665.o \
		i2cswitch.o \
		hdmimon.o \
		uart16550.o \
		upet/spi.o \
		upet/max3421e.o \
		upet/usbdev.o \
		upet/usbhid.o \
		upet/usbhub.o \
		upet/usbhost.o \
		upet/usbinput.o \
		pet/petkeys.o \
		pia.o \
		via.o \
		parallel.o \
		pet/piavia.o \
		emu65816.o \
		asm6502.o \
		sdcard.o \
		rtc.o \

CSAOBJ = 	csa/xcsa.o \
		csa/csamem.o \
		csa/csaio.o \
		pet/petvideo.o \
		pet/petkeys.o \
		pia.o \
		via.o \
		parallel.o \
		pet/piavia.o \
		emu6502.o \
		asm6502.o \

MONOBJ =	mon/mon.o \
		mon/labels.o

ALLOBJ =	$(COMMONOBJ) $(C64OBJ) $(PETOBJ) $(MONOBJ) $(CSAOBJ) $(UPETOBJ) $(SDLOBJ)

DEPDIR=.dep

include $(wildcard $(DEPDIR)/*.d)
include $(wildcard $(DEPDIR)/*/*.d)

MAKEDEPEND = $(CC) -E -MM -I. $(SDLINCLUDE) $< > $(DEPDIR)/$*.d
#MAKECSADEPEND = $(CC) -E -MM -I. -Ipet $< > $(DEPDIR)/$*.d

$(DEPDIR):
	@mkdir -p $@ $@/pet $@/c64 $@/csa $@/mon $@/upet $@/sdl

%.o : %.c $(DEPDIR)
	$(MAKEDEPEND)
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -c -o $@ $<

emu65816.o : emu65816.c $(DEPDIR)
	$(CC) $(CFLAGS) -I. -I../lib65816 -I../lib65816/build -c -o $@ $<


depfiles: $(DEPDIR) 

test-via:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -o "$$tmp" test_via.c via.c && "$$tmp"
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" sdl/test_sound.c -ldl && "$$tmp"
	@dir=$$(mktemp -d); trap 'rm -f "$$dir/libSDL2-2.0.so.0" "$$dir/test"; rmdir "$$dir"' EXIT; \
	$(CC) $(CFLAGS) -shared -fPIC -o "$$dir/libSDL2-2.0.so.0" sdl/test_audio_device.c && \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$dir/test" sdl/test_via_audio.c via.c sdl/sound.c -ldl && \
	LD_LIBRARY_PATH="$$dir" "$$dir/test" && \
	XCBM_TEST_TIMING=1 LD_LIBRARY_PATH="$$dir" "$$dir/test" && \
	XCBM_TEST_NO_AUDIO=1 LD_LIBRARY_PATH="$$dir" "$$dir/test"

test-pet-keyboard:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet -o "$$tmp" pet/test_keyboard_timing.c pet/petkeys.c upet/sdlkeys.c && "$$tmp"
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet $(SDLINCLUDE) -o "$$tmp" \
		sdl/test_keyboard_repeat.c pet/petkeys.c upet/sdlkeys.c -ldl && "$$tmp"

test-crtc-render:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) $(SDLINCLUDE) -o "$$tmp" pet/test_crtc_render.c pet/crtc_render.c && "$$tmp"
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" pet/test_video_start.c \
		pet/petvideo.c pet/petio.c pet/crtc_render.c curses.c -lncurses && \
		"$$tmp" missing && "$$tmp" invalid && "$$tmp" valid && \
		"$$tmp" pet && "$$tmp" default && "$$tmp" binary && "$$tmp" csa && "$$tmp" unavailable

test-viccy2:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" upet/test_viccy2.c upet/viccy2.c upet/hsg.c ef936x.c && "$$tmp"
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" upet/test_upetmem.c upet/upetmem.c && "$$tmp"

# drawing engine and HSG card, with the memory mapping
test-hsg:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" upet/test_hsg.c upet/hsg.c ef936x.c \
		upet/viccy2.c upet/upetmem.c upet/ctrl.c upet/hal.c && "$$tmp"

# HAL PCG-6500, with the register banks and the display
# (hsg.c and ef936x.c only because ctrl.c and viccy2.c use them)
test-hal:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" upet/test_hal.c upet/hal.c upet/hsg.c ef936x.c \
		upet/viccy2.c upet/upetmem.c upet/ctrl.c && "$$tmp"

test-uart:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -o "$$tmp" test_uart16550.c uart16550.c && "$$tmp"
	@tmp=$$(mktemp); obj=$$(mktemp); trap 'rm -f "$$tmp" "$$obj"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -ffunction-sections \
		-Dmain=upetemu_main -c -o "$$obj" upet/upetemu.c && \
	$(CC) $(CFLAGS) -I. -Iupet -Ipet -o "$$tmp" \
		upet/test_serial.c upet/serial.c upet/upetio.c uart16550.c rtc.c "$$obj" \
		-Wl,--gc-sections && \
		"$$tmp" disabled && "$$tmp" one && "$$tmp"

test-spi-rtc:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet -o "$$tmp" upet/test_spi_rtc.c upet/spi.c && "$$tmp"
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -o "$$tmp" test_rtc.c rtc.c -Wl,--wrap=clock_gettime -Wl,--wrap=time && "$$tmp"

# I2C master, switch and HDMI monitor
test-i2c:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet -o "$$tmp" upet/test_i2c.c upet/i2c.c \
		pca9665.c i2cswitch.c hdmimon.c && "$$tmp"

# "host" uses a fake libusb, so no real USB device is needed
test-usb:
	@dir=$$(mktemp -d); trap 'rm -f "$$dir/libusb-1.0.so.0" "$$dir/test"; rmdir "$$dir"' EXIT; \
	$(CC) $(CFLAGS) -shared -fPIC -o "$$dir/libusb-1.0.so.0" upet/test_libusb.c && \
	$(CC) $(CFLAGS) -I. -Iupet -o "$$dir/test" upet/test_usb.c upet/max3421e.c upet/usbdev.c \
		upet/usbhid.c upet/usbhub.c upet/usbhost.c -ldl && \
	for t in none kbd mouse hub out int; do "$$dir/test" $$t || exit 1; done && \
	LD_LIBRARY_PATH="$$dir" "$$dir/test" host

test-viccy2-sdl:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -DVICCY2_USE_SDL -I. $(SDLINCLUDE) -o "$$tmp" \
		upet/test_viccy2.c upet/viccy2.c upet/hsg.c ef936x.c sdl/graphlib.c -ldl && "$$tmp"

test-upet-keys:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet $(SDLINCLUDE) -o "$$tmp" \
		upet/test_sdlkeys.c upet/sdlkeys.c pet/petkeys.c sdl/graphlib.c \
		$$(pkg-config --libs sdl2) -ldl -lncurses && DISPLAY=:dummy SDL_VIDEODRIVER=dummy "$$tmp"

test-upet-text:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet $(SDLINCLUDE) -o "$$tmp" \
		upet/test_sdltext.c upet/sdlkeys.c pet/petkeys.c sdl/graphlib.c \
		$$(pkg-config --libs sdl2) -ldl -lncurses && DISPLAY=:dummy SDL_VIDEODRIVER=dummy "$$tmp"

test-menu:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -o "$$tmp" sdl/test_menu.c sdl/sdlmenu.c sdl/graphlib.c \
		$$(pkg-config --libs sdl2) -ldl && DISPLAY=:dummy SDL_VIDEODRIVER=dummy "$$tmp"

test-upet-close:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet $(SDLINCLUDE) -o "$$tmp" \
		upet/test_upet_close.c upet/viccy2.c upet/hsg.c ef936x.c sdl/graphlib.c \
		$$(pkg-config --libs sdl2) -ldl && DISPLAY=:dummy SDL_VIDEODRIVER=dummy "$$tmp"

test-updemo:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	$(CC) $(CFLAGS) -I. -Iupet -I../lib65816 -I../lib65816/build $(SDLINCLUDE) \
		-o "$$tmp" upet/test_updemo.c upet/upetmem.c upet/ctrl.c upet/hal.c \
		upet/viccy2.c upet/hsg.c ef936x.c upet/i2c.c pca9665.c i2cswitch.c hdmimon.c \
		emu65816.c ../lib65816.a && "$$tmp" ../tests/updemo
 
$(XCBMLIB):
	test -d $(XCBMLIB) || mkdir $(XCBMLIB)

xcbm8032: $(XCBMLIB) $(PETOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ) pet/crtc_render.o upet/sdlkeys.o
	cc  -o $(XCBMLIB)/xcbm8032  $(PETOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ) pet/crtc_render.o upet/sdlkeys.o $(LIBS) -ldl

xcbm64: $(XCBMLIB) $(C64OBJ) $(COMMOBJ) $(MONOBJ)
	cc  -o $(XCBMLIB)/xcbm64  $(C64OBJ) $(COMMOBJ) $(MONOBJ) $(LIBS)

xcsa: $(XCBMLIB) $(CSAOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ) pet/crtc_render.o upet/sdlkeys.o
	cc  -o $(XCBMLIB)/xcsa  $(CSAOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ) pet/crtc_render.o upet/sdlkeys.o $(LIBS) -ldl

xupet: $(XCBMLIB) $(UPETOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ)
	cc  -o $(XCBMLIB)/xupet  $(UPETOBJ) $(COMMOBJ) $(MONOBJ) $(SDLOBJ) $(LIBS) ../lib65816.a -ldl

clean:
	rm -f $(COMMOBJ) $(C64OBJ) $(PETOBJ) $(MONOBJ) xcbm.dep c64.log
	rm -rf $(DEPDIR)

