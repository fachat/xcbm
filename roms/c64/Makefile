ARCHIVE=http://www.zimmers.net/anonftp/pub/cbm

.DELETE_ON_ERROR:

all: c64kernl.rom c64basic.rom

c64kernl.rom:
	curl -f -o c64kernl.rom $(ARCHIVE)/firmware/computers/c64/kernal.901227-03.bin

c64basic.rom:
	curl -f -o c64basic.rom $(ARCHIVE)/firmware/computers/c64/basic.901226-01.bin

# the ROMs are only downloaded, so there is nothing to clean. distclean removes them
clean:

distclean: clean
	rm -f c64kernl.rom c64basic.rom

