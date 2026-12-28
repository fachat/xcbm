ARCHIVE=http://www.zimmers.net/anonftp/pub/cbm

ROMS=pet.rom 

BASIC=basic-4-b000.901465-23.bin basic-4-c000.901465-20.bin basic-4-d000.901465-21.bin
KERNEL=kernal-4.901465-22.bin
EDIT=edit-4-80-n_unk.bin
CHAR=characters-2.901447-10.bin

.DELETE_ON_ERROR:

all: csa.rom char.rom

%.bin:
	curl -f -o $@ $(ARCHIVE)/firmware/computers/pet/$@

empty4k:
	dd if=/dev/zero of=empty4k bs=4096 count=1

char.rom: $(CHAR)
	cp $< $@

pet.rom: $(BASIC) $(KERNEL) $(EDIT) empty4k
	cat empty4k empty4k empty4k $(BASIC) $(EDIT) $(KERNEL) > pet.rom

csa.rom: pet.rom initmmu reset
	../rompatch -o csa.rom -p 0x7e00 initmmu -p 0x7ffc reset pet.rom

initmmu: initmmu.a65
	xa -o $@ $<

reset: reset.a65
	xa -o $@ $<

# keeps the downloaded ROMs, use distclean to remove them as well
clean:
	rm -f $(ROMS) empty2k empty4k initmmu pet.rom csa.rom char.rom reset

distclean: clean
	rm -f *.bin



