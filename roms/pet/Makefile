ARCHIVE=http://www.zimmers.net/anonftp/pub/cbm

ROMS=petbasic4.rom petkernel4.rom petedit4.rom char.rom

CHAR=characters-2.901447-10.bin

.DELETE_ON_ERROR:

all: $(ROMS)

%.bin:
	curl -f -o $@ $(ARCHIVE)/firmware/computers/pet/$@

petbasic4.rom: basic-4-b000.901465-23.bin basic-4-c000.901465-20.bin basic-4-d000.901465-21.bin
	cat $^ > $@

petkernel4.rom: kernal-4.901465-22.bin
	cat $^ > $@

# BASIC4 N-keyboard, no CRTC
#petedit4.rom: edit-4-n.901447-29.bin
petedit4.rom: edit-4-80-n_unk.bin
	cat $^ > $@

char.rom: $(CHAR)
	cp $< $@

# keeps the downloaded ROMs, use distclean to remove them as well
clean:
	rm -f $(ROMS)

distclean: clean
	rm -f *.bin


