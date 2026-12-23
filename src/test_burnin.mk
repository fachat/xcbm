# Headless runner for PRG files (e.g. the PET burn-in test) on the Micro-PET
# emulation. Uses the object lists from the Makefile.
#
#   make -f test_burnin.mk test_burnin
#
#   cd ../roms/upet
#   ../../src/test_burnin -d . -R spi.rom -k 8 path/to/pet_burnin 9000000 40000000
#
# -k 8 selects BASIC 4/80 columns in the boot menu, the PRG is injected after
# 9M cycles, and the run stops after 40M cycles. Add -H LOW32KFONLY to
# simulate an older FPGA, -H EXTRAM for the Ultra-CPU 3.0A with its extended RAM.
# Exit status 0 if the screen shows "OK" and no "BAD".

include Makefile

BURNIN_OBJ = $(filter-out upet/upetemu.o,$(UPETOBJ)) $(COMMOBJ) $(MONOBJ) $(SDLOBJ)

test_burnin: upet/test_burnin.c $(BURNIN_OBJ) upet/upetemu.c
	$(CC) $(CFLAGS) -I. $(SDLINCLUDE) -ffunction-sections -Dmain=upetemu_main -Dusage=upetemu_usage \
		-c -o upet/upetemu_lib.o upet/upetemu.c
	$(CC) $(CFLAGS) -I. -Iupet -I../lib65816 -I../lib65816/build $(SDLINCLUDE) -o $@ \
		upet/test_burnin.c upet/upetemu_lib.o $(BURNIN_OBJ) $(LIBS) ../lib65816.a -ldl -Wl,--gc-sections
