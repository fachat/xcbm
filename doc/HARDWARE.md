
# FPGA code for the MicroPET 3.x, Ultra-CPU 2.x, and Ulti-PET 1.x

This is part of a larger project with multiple boards, with [upet_family](https://github.com/fachat/upet_family) as parent repository.

The three boards from the title use a Spartan 6 FPGA, that is programmed with the 
VHDL code from this repository.

All three boards use the same basic architecture based on the [Ultra-CPU](https://github.com/fachat/csa_ultracpu), which
contains the CPU, RAM, FPGA, video output, etc, and uses I/O via the CS/A bus.
The [Micro-PET](https://github.com/fachat/cbm_micropet) uses this and integrates the standard PET I/O onto a single PCB.
The [Ulti-PET](https://github.com/fachat/cbm_ultipet) further integrates additional CS/A boards, and adds more functionality 
on top. See the linked pages for more information.

In these boards the FPGA sits between the 65816 CPU and the Video (Media) RAM. In addition to 
the video RAM access it provides the timing and memory mapping and controls select signals
for RAM directly connected to the CPU, a CS/A bus, and/or specific select signals
for PET I/O chips. Also, it provides a DMA engine for DAC audio output, and an
SPI interface for various other devices.

![Micro-PET architecture](images/upet-system-architecture.png)

The FPGA uses the video RAM
to create a VGA video output with 768x576 resolution at 60 Hz. When the CPU 
tries to access this memory, it is halted by stretching Phi2 until there is no 
access needed for video output or DAC DMA.

## Overview

The programmable logic implements a number of features that are addressable in the I/O area 
at $e8xx. In addition, there are standard locations for I/O that is provided by the
Ulti-PET board, or available as add-on-cards to the Ultra-CPU's CS/A bus.

The address ranges marked with "BUS" are routed to the CS/A bus connector and activated
by using the /IOSEL bus line. Either the boards on the CS/A bus or the Ulti-PET board
then decode the addresses further. The two PIAs and the VIA get their own select lines from
the FPGA in the Micro-PET though.

This is an overview on the address ranges and FPGA register set:

- $e800-$e807: System control ports (built-in, see below)
- $e808-$e80b: [SPI interface](SPI.md), built-in to the FPGA
- $e80c-$e80f: BUS: I2C interface 
- $e810-$e813: BUS: PET PIA 1 (directly in the Micro-PET)
- $e818-$e81f: BUS: UART 1 for RS232
- $e820-$e823: BUS: PET PIA 2 (directly in the Micro-PET)
- $e828-$e82f: BUS: UART 2 for TTL serial / UEXT serial
- $e830-$e83f: [DAC audio interface](DAC.md), built-in to the FPGA
- $e840-$e84f: BUS: PET VIA  (directly in the Micro-PET)
- $e850-$e85f: BUS: VIA for (Fast) IEC and 5V SPI
- $e860-$e87f: BUS: DUAL SID Board SID 1 
- $e880-$e8df: [Video interface](VIDEO.md) or [below](#crtc-emulation) (built-in to the FPGA; 96 bytes when memory-mapped)
- $e8e0-$e8ff: BUS: DUAL SID Board SID 2

### xupet VIA and PIA

The VIA is emulated cycle by cycle on the 1 MHz bus clock, as a C version of the FPGA VIA of
the CS/A PETIO board (`cbmio/petio/via6522*.vhd`). The PIAs follow `cbmio/petio/pia6520.vhd`
(interrupt flags are set on the active edge whether or not the interrupt is enabled, CA2/CB2
input flags, handshake/pulse/manual output modes). With these the emulator passes the
`pet_viapia_tests`.

`-H VIAPIATESTS` wires the userport test fixture those tests need:
PA0-PA1, PA2-PA3, PA5-PA6, PA4-PB3, PA7-CB2, PIA1 PA7 (DIAG)-CB1, and CA2-CA1.
Pins that are not driven are pulled up; where two outputs drive the same wire, low wins.

### xupet serial ports

The xupet emulator can provide two optional 16550-compatible UARTs at
$e818-$e81f (UART1) and $e828-$e82f (UART2). Both are disabled by default.
Enable them with, for example:

```sh
./bin/xupet -H UART1,+UART2 2>serial-devices.txt
```

`-H` (or `--hardware=`) takes comma-separated, case-sensitive entries. A UART
name or `+` enables it; `-` disables it. Entries are applied in order and the
option may be repeated. Unknown names and empty entries are errors.

Each enabled UART creates a Linux pseudo-terminal. Its slave path (for
example `/dev/pts/3`) is reported on standard error and in `upet.log`; open
that path in a terminal program such as minicom. The device exists only while
xupet is running. Configure the terminal for raw data and disable hardware
flow control. Each port is independent.

The emulation includes 5–8-bit word lengths, the divisor latch, interrupt identification and
enables, 16-byte FIFOs, FIFO trigger and receive timeout interrupts, line and
modem status, and internal loopback. Serial timing uses a 1.8432 MHz UART
clock and is approximate in emulated time. A pseudo-terminal transfers bytes,
not electrical signals: parity, framing and break errors are not generated,
and external modem inputs are fixed (CTS, DSR and DCD asserted; RI inactive).
Host serial settings do not change the emulated UART divisor.

### xupet RTC and EEPROM

SPI select 5 provides an MCP79510-compatible RTC, 64-byte SRAM and 128-byte
EEPROM. The RTC starts from the host's local time and then advances with the
emulated time (as the real chip does relative to the CPU and the VIA timers),
independently of subsequent host clock changes. If the emulator runs slower
than real time, the RTC falls behind the host clock. With `-H REALCLK` the RTC
runs on the host clock instead (a monotonic clock, so it also ignores host clock
changes); it then stays in step with real time. Timing tests of the RTC against
the emulated machine (such as the burn-in RTC test) need the emulated time, and
fail with `REALCLK`. The guest can read and
set the RTC without changing the host clock.
Set a deterministic initial local calendar value (years 2000–2099) with:

```sh
./bin/xupet -H UART1,RTC=20240229-2359 -C rtc.bin
```

`-C` (or `--rtc=`) loads the EEPROM image and saves it on normal emulator
exit, including monitor and window close. A missing file starts erased; without
`-C`, EEPROM changes are temporary. The image contains 128 EEPROM bytes,
16 protected ID bytes and one nonvolatile status byte; an existing 128-byte
EEPROM-only image is also accepted. SRAM and the clock are not persisted.
The RTC supports its calendar, oscillator stop/start and alarm flags. EEPROM
writes are immediate; hardware write-cycle timing, clock trim, output pins,
battery failure and power-fail timestamps are not simulated.


The assumed default boards used are 
- [PETIO](http://www.6502.org/users/andre/csa/petio/index.html): provides all the PET I/O with the two PIAs and the VIA
- [DUALSID](http://www.6502.org/users/andre/csa/dualsid/index.html): provides up to two SID sound devices
- [IEC/UART](http://www.6502.org/users/andre/csa/iecuart/index.html): provides the second VIA for 5V SPI, and (fast) serial IEC bus

In addition, if enabled, the PET 8296 control port is available:

- $fff0 (65520)  [8296 memory control (8296 memory map only)](#8296-control-port)

## System Control Ports

This is an overview on the register set:

- $e800 (59392)  [Register bank select](#e800-59392-register-bank-select)
- $e801 (59393)  [Memory map control](#e801-59393-memory-map-control)
- $e802 (59394)  [Low32k bank](#e802-59394-low32k-bank)
- $e803 (59395)  [Speed control](#e803-59395-speed-control)
- $e804 (59396)  [bus window](#e804-59396-bus-window)
- $e805 (59397)  [video window map](#e805-59397-video-window)
- $e806 (59398)  [page 9 map](#e806-59398-page9-map)
- $e807 (59399)  [Video control](#e807-59399-video-control)

### $e800 (59392) Register Bank Select

Select the register bank used at addresses $e801-$e80f. 
Functionality aims to implement the [Standard for CBM/PET Memory-Mapped Extensions](https://github.com/DLehenbauer/cbm-pet-extensions/blob/main/docs/core-standard.md) 
started by Daniel Lehenbauer.

Currently only these banks are supported:

- $ff - legacy Micro-/Ulti-PET page, with registers as described here.

#### Hardware detection (goal, not yet implemented)

The goal is to implement the discovery and identification scheme of the standard:

- Bank $e8: open bus. Reads from $e800-$e80f return $e8, writes to $e801-$e80f are ignored. 
  Selected on power-on reset, so the extensions are invisible until software selects another bank.
  Note: software (incl. the boot code) then has to select bank $ff before using the registers below.
- Bank $00: discovery and identification, see below.
- Bank $ff (and downwards): private Micro-/Ulti-PET registers.

Detection: select bank $e8 and check that $e801 reads $e8; then select bank $00 and check that $e801 reads $e2.

Bank $00 registers:

| Address | Name | Contents |
|---|---|---|
| $e801 | FORMAT | always $e2 |
| $e802 | HWID_L | hardware ID low byte: board family and FPGA generation (see below) |
| $e803 | HWID_H | hardware ID high byte: fixed $af |
| $e804 | HW_MAJOR | board version, major/minor as high/low nibble, e.g. $14 for 1.4, $30 for 3.0 |
| $e805 | HW_MINOR | feature level (see below) |
| $e806-$e80e | CAP | capability bits for standard banks (none defined yet) |
| $e80f | STR_BANK | first private bank with a printable ID string, or $00 |

HWID_L high nibble (board family):

- $0x: Micro-PET
- $1x: Ultra-CPU
- $2x: Ulti-PET. Where Ulti-PET and Ultra-CPU use the same FPGA setup (e.g. ShellUltra), it is $2x also on the Ultra-CPU.

HWID_L low nibble (hardware generation):

- 0: CPLD (for completeness only - the CPLD is too small to implement this scheme)
- 1: Spartan6 XC6SLX9, like most boards
- 2: Spartan6 XC6SLX25, like the Ultra-CPU 3

HW_MINOR (feature level):

- $00: b/w video (CPLD level)
- $01: colour and VGA video output
- $02: HDMI video output
- $03: HDMI and additional RAM (Ultra-CPU 3.0, additional RAM not yet utilized)

Examples: Ulti-PET 1.3a = HWID $af21, HW_MAJOR $13, HW_MINOR $01; Ultra-CPU 3.0a = HWID $af12, HW_MAJOR $30, HW_MINOR $03.


### $e801 (59393) Memory Map Control

- Bit 0: 0= allow cross-bank access in emulation mode, 1= lock CPU into bank 0 in emulation mode
- Bit 1: 0= normal mode, 1= initial boot mode, swap FRAM and VRAM (see above)
- Bit 2: unused, must be 0
- Bit 3: 0= 8296 mode is disabled / locked ($fff0 disabled); 1= 8296 control port $fff0 enabled
- Bit 4: 0= $009xxx is writable, 1= write protected
- Bit 5: 0= $00Axxx is writable, 1= write protected
- Bit 6: 0= $00Bxxx is writable, 1= write protected
- Bit 7: 0= $00C000-$00FFFF is writable, 1=write protected (except I/O window at $e8xx)

### $e802 (59394) Low32k Bank Control

- Bit 0-7: number of the 32k page mapped into the lowest 32k of bank 0:
  - $00-$0f: one of the 16 32k pages of the 512k Fast RAM ($000000-$07ffff)
  - $10-$1f: one of the 16 32k pages of the 512k Video RAM ($080000-$0fffff)
  - $20-$3f: the CS/A bus memory (via /MEMSEL)
  - $40-$ff: nothing mapped

This allows re-mapping the lower 32k of bank 0, i.e. including stack and zeropage/direct page
areas between multiple locations in fast or video RAM, or bus memory.
The register can be read back.

Older FPGA versions only use bits 0-3 and only map Fast RAM; bits 4-7 are ignored and read
back as 0. The emulator simulates this with the hardware option `-H LOW32KFONLY`.
The emulator has no CS/A bus memory: with $20 and above the low 32k read as an empty bus.

The original CPLD Micro-PET is simulated with `-H CPLD`. It has the video control register at
$e800 (b0 hires, b1 80 columns, b2 as bit 2 of $e807, b3 single pixel rows, b4 duplicate
instead of blank raster lines, b7 video off), no colour RAM, a 4k $8xxx window in one of four
4k blocks ($e805 bits 1-2, bit 0 swaps the 2k halves), no $e804/$e806/$e807, and only the CRTC
registers R9 and R12 (640x480 at 60 Hz). The low 32k bank works as with `LOW32KFONLY`.
The control registers $e800-$e807 are write-only on the CPLD; the emulator reads them as 0.
The CPLD has no CS/A bus, and its VIA and PIAs are on the board, clocked with the CPU clock,
so I/O accesses do not wait for a 1 MHz bus cycle (the emulator's VIA timers still count at
the bus clock, see below).
With `-H CPLD`, the emulator also uses the timing of the 12.5 MHz system: a 50 MHz clock with
48 clock cycles per bus cycle, so the CPU runs at 12.5 MHz and the "1 MHz" bus and timer clock
at 50/48 = 1.042 MHz. The 1/2/4 MHz cycles end 12, 24, 36 and 48 clocks into each bus cycle,
$e803 has no bit 7 (bogus cycles always wait), and the screen interrupt comes every 16.77 ms
(800 x 524 dots at 25 MHz), i.e. every 17466 2/3 bus clock cycles.

### $e803 (59395) Speed Control

- Bit 0/1: speed mode
  - 00 = 1 MHz
  - 01 = 2 MHz
  - 10 = 4 MHz
  - 11 = 13.5 MHz with wait states for video access to VRAM
- Bit 2-6: unused, must be 0
- Bit 7: when set, do hide bogus CPU cycles (VPA=VDA=0) inside phi1 if not on full speed

The CPU always runs on the 13.5 MHz memory clock (54 MHz / 4). At 1, 2 and 4 MHz, the high
phase of phi2 is stretched until the next 1, 2 or 4 MHz slot. Bogus cycles (VDA=VPA=0) wait for
a slot as well, unless bit 7 is set: then they run at full speed in the time the CPU would wait
anyway, so that real memory accesses can follow each other in consecutive slots. Accesses to the
CS/A bus (including the PET I/O chips) are always synchronized to the 1 MHz bus clock.
The emulator (xupet) implements this timing; it does not emulate the wait states for video RAM
accesses at full speed.

### $e804 (59396) Bus window

The board uses all CPU banks between and including 0 and F, i.e. 1 MByte of RAM.
The 1 MB CS/A bus is actually mapped into the CPU address space as banks $10-$1F, so
all the memory is accessible.

To allow to use some boards that have space in bank 0 on the CS/A bus that should be used
in bank 0 of the CPU, two windows of the CS/A bus can be mapped into bank 0 of the CPU:

- Bit 0: map $9xxx of the CS/A bus into $9xxx of CPU bank 0
- Bit 1: map $Cxxx of the CS/A bus into $Cxxx of CPU bank 0
- Bit 2: if bit 0=1, when set, maps $9xxx to CS/A I/O instead of memory
- Bit 3: n/a (if bit 1=1, when set, maps $cxxx to CS/A I/O instead of memory)
- Bit 4-7: unused, must be 0

Note that when using I/O instead of memory (i.e. /IOSEL instead of /MEMSEL on the expansion bus),
the window at $x8xx is reserved and will have the on-board I/O mapped to it.
That includes the PIAs, VIAs, UARTs, I2C, and SIDs.

### $e805 (59397) Video window

#### Char/Colour map mode (video control b3=0)

The video window applies to the non-8296 mode as follows:

- Bit 0-2: address of character video memory block the $80xx-$87ff window points to; possible addresses in VRAM bank 0 (CPU bank 8) are:
  - $80xx 
  - $88xx
  - $90xx
  - $98xx
  - $a0xx
  - $a8xx
  - $b0xx
  - $b8xx
- Bit 3-7: unused, must be 0

The start of the colour window in video RAM is moved according to the bits 0-2 of the video window register.
So, the colour RAM window at $8800-$8fff maps correspondingly to start at 
  - $c0xx
  - $c8xx
  - ...
  - $f8xx

#### Char only (8296) mode (video control b3=1)

In this mode, the colour window is switched off, and normal video memory is mapped instead (i.e. the full 4k of video window
is mapped into the character memory. 

Bits 0-2 still select the start of the window in 2k steps: $8000-$87ff shows the
selected 2k block, $8800-$8fff the next one (wrapping around from $b800 to $8000).

### $e806 (59398) Page 9 Map

Bit 7: enable mapping of page 9 ($9xxx) into the media RAM
Bit 0-6: A12-A18 for memory that is mapped from the low Megabyte of memory into the
window at $9xxx.

(TODO: define which has precedence)

### $e807 (59399) Video Control

- Bit 0: HDMI mode 1= HDMI output on shared VGA/HDMI output lines, 0= VGA output (default)
- Bit 1: set to 1 to force 80 column mode; 0= set 80 col mode from VICCY registers
- Bit 2: 0= screen character memory in bank 0, 1= character memory only in video bank (see memory map)
- Bit 3: 0= map char/colour RAM in $8xxx, 1= map only character memory
- Bit 4: unused, must be 0
- Bit 6-5: video window size
   - 00 = 1k
   - 01 = 2k
   - 10 = 4k
   - 11 = 8k (2nd 4k write only)
- Bit 7: 0= video enabled; 1= video disabled

#### Screen mirror in bank 0 (bit 2)

The CRTC reads its video data from the video bank in VRAM.
This is not mapped to bank 0 in the CPU address space, as it is "slow" memory, because
the available memory bandwidth is shared with the video access.

To allow the PET code to directly write to $8xxx for character video memory, Bit 2 maps
the $8xxx window in CPU bank 0 to the VRAM video bank.

Note that with the register $e805, the position of the video window in the video bank
can be changed (while it stays at $8xxx in the CPU memory bank 0). This allows 
for easy switching between multiple screens beyond the 4k limit of the PET video memory
window at $8xxx.

#### Colour RAM mapping (bit 3)

In normal mode (bit 3 = 0), the memory window at $8xxx is split into 2k of character memory
and 2k of colour memory. 
This conflicts with the 8296 video RAM mapping, as that machine has a full 4k of 
read/write character memory at $8xxx.
Set bit 3 to 1, to disable the colour memory map in $8800-$8fff.

Note, that the 8296 has another 4k of write only (!) video memory at $9xxx.
In this area, reads come from an option ROM (when used), while writes go to the
video memory. 

#### Video window size (bit 5/6)

These two bits define the size of the video mapping window. Options are

- 1k: for 40 column video without colour, the rest (3k) of the window are write-protected
- 2k: for 80 column video without colour, the rest (2k) of the window are write-protected
- 4k: for 40/80 column video with colour
- 8k: for 40/80 column video with colour, and enabling write-through to video RAM in $9xxx for 8296 compatibility

### 8296 control port

This write only control port at $fff0 (65520) enables the RAM mapping in the upper 32k of bank 0, as implemented
in the 8296 machine. The address of this port is $FFF0.
To enable it, bit 3 in the Memory Map Control register must be set.

- Bit 0: 0= write enable in $8000-$bfff, 1= write protected
- Bit 1: 0= write enable in $c000-$ffff, 1= write protected
- Bit 2: select one of two block to map for $8000-$bfff (starts either $010000 or $018000)
- Bit 3: select one of two block to map for $c000-$ffff (starts either $014000 or $01c000)
- Bit 4: - unused, must be 0 -
- Bit 5: 0= RAM in $8xxx, 1= screen peek-through the mapped RAM
- Bit 6: 0= RAM in $e8xx, 1= I/O peek-through the mapped RAM
- Bit 7: 0= RAM mapping disabled, 1=enabled

## CRTC emulation

The *Viccy* Video code (partially) emulates a subset of the CRTC registers - but adds a lot of more registers and functionality on top.

After reset, as usual with the CRTC, you have to write the register number to index register $e880 (59520),
the write the value to write to the register to $e881 (59521).
Viccy provides a way to read the index register, and auto-increment the index register on access to the data registers.
Also, the 96 Viccy registers can be mapped into I/O memory.

See the [Viccy](VIDEO.md) description for more details.

## Memory Map

The memory map looks as follows. There are 512k "Fast" RAM
that make up banks 0-7, and 512k "Video" RAM that make up banks 8-15.

### Standard Map

This map describes the standard memory map, that is enabled after the
SPI boot code has executed and initiated the memory map.

RAM bank 8 is the "video" bank in that hires graphics and character ROMs 
are mapped here. The character data is be mapped there as well but can be
mapped for writing to bank 0 using bit 2
of the control register (see below).

RAM bank 1 is the one used for the 8296 RAM extension (that is mapped into the
upper 32k of bank 0 when the 8296 control register at $fff0 is set.

    Video   +----+ $100000
    RAM     |    |         VRAM 
            |    |         bank 15 
            +----+ $0f0000
            |    |
             ...
            |    |
            +----+ $090000
            |    |         VRAM
            |    |	   bank 8 (video)
            +----+ $080000
    Fast    |    |         FRAM
    RAM     |    |         bank 7
            +----+ $070000
            |    |
             ...
            |    |
            +----+ $020000
            |    |         FRAM
            |    |         bank 1 (8296 mapped memory)
            +----+ $010000
            |    |         FRAM (PET ROM / I/O / 4k Video mapped from VRAM) $8000-$ffff
            |    |         FRAM (lower 32k)
            +----+ $000000


![MicroPET Typical memory map](images/mem-map.png)

### Init Map

When the CPU boots, it tries to do so from bank 0. Here we have RAM, so we have to provide some 
initial mapping.

The problem here is that the CPU boots from bank 0, but the CPLD can only
write to Video RAM. So, the boot code from the SPI Flash can only be written
into Video RAM to boot the CPU. Therefore, a bit in the control register
switches the two RAM areas. On hardware reset the Video RAM is mapped to 
banks 0-7 and Fast RAM to banks 8-15. 

The first thing the boot code does is to copy itself to Fast RAM, and
switch over the two RAM chips.

![MicroPET Boot memory map](images/boot-map.png)

### Video Map

#### Character memory

The following diagram describes the way that the character video memory is addressed.

             Video    +----+ $090000
             BANK     |    |        
                      |    |	 
                      |    |	 
                      +----+ $08e000	 
     CPU              |    |	 
     Bank 0           |    |
       |              |    |	 
       |              +----+ $08c000
       |      /---->  |    |	BCtrl 4/5 -> 11 / CRTC12 -> $30
     $9000    |       +----+ $08b000
       | -----+---->  |    |	BCtrl 4/5 -> 10 / CRTC12 -> $20
     $8000    |       +----+ $08a000
       |      |\--->  |    |	BCtrl 4/5 -> 01 / CRTC12 -> $10
       |      |       +----+ $089000
       |      \---->  |    |	BCtrl 4/5 -> 00 / CRTC12 -> $00
       |              +----+ $088000
       |              |    |	 
                      |    |	 
                      |    |	 
                      +----+ $088000	 
                      |    |	 
                      |    |	 
                      |    |	 
                      +----+ $086000	 
                      |    |	 
                      |    |	 
                      |    |	 
                      +----+ $084000	 
                      |    |	 
                      |    |	 
                      |    |	 
                      +----+ $082000	 
                      |    |	 
                      |    |	 
                      |    |	 
                      +----+ $080000

       
Using the Bank control register, the $8xxx window in bank 0 (if enabled via Video control
register), maps to one of four 4k blocks in the video RAM. 
The four blocks start at $088000, $08a000, $08b000, and $08c000 repectively.

At the same time CRTC register 12 can be used to fetch the video data from 
any of the blocks starting at 1k boundaries from $088000 ... $08cc00.

This way one character video block can be mapped to CPU bank 0, while the CRTC
fetches its video output data from another video output block.
This can be used to implement double buffering, or even multiple virtual
"machines" 

#### Character generator memory

The following diagram describes the way that the char generator memory is addressed.
The Character generator memory is the memory that holds the pixel data for each character.
Each character has 16 consecutive bytes, so that the maximum of 9 pixel rows per
character can be handled. As a character has 16 bytes, a character set of 256 characters
has a character generator of 4k.

The Bank Control register allows to select 4 blocks of 8k for the character generator memory,
located at the lower half of the Video Bank 8.
In each 8k, there are two sets of character generators, of 4k each. The one to use is selected by the
VIA CA2 output pin as on the PET.


       Video    +----+ $090000
       BANK     |    |        
                |    |	 
                |    |	 
                +----+ $08e000	 
                |    |	 
                |    |
                |    |	 
                +----+ $08c000
                |    |
                |    |
                |    |
                +----+ $08a000
                |    |	 
                |    |
                |    |	 
                +----+ $088000	 
                |    |	      CRTC12.6/7 -> 11, VIA CA2=1 
                +----+ $087000	 
                |    |	      CRTC12.6/7 -> 11, VIA CA2=0 
                +----+ $086000	 
                |    |	      CRTC12.6/7 -> 10, VIA CA2=1 
                +----+ $085000	 
                |    |	      CRTC12.6/7 -> 10, VIA CA2=0
                +----+ $084000	 
                |    |	      CRTC12.6/7 -> 01, VIA CA2=1
                +----+ $083000	 
                |    |	      CRTC12.6/7 -> 01, VIA CA2=0
                +----+ $082000	 
                |    |	      CRTC12.6/7 -> 00, VIA CA2=1
                +----+ $081000	 
                |    |	      CRTC12.6/7 -> 00, VIA CA2=0
                +----+ $080000
        

## Code

The code contains three modules:

- VideoColorVGA.vhd: the video controller part
-- VideoVGACanvas70m.vhd: general VGA timing
-- VideoBorder.vhd: horizontal border
-- VideoVBorder.vhd: vertical border
-- Sprite.vhd: sprite code
- ClockVGA17M.vhd: clock generation
- MapperPET.vhd: memory mapping
- Top.vhd: glue logic and timing
- Spi.vhd: SPI module
- DAC.vhd: DAC module
- ShellUltra.vhd: outermost module for the Ultra-CPU and Ulti-PET
- ShellUPet.vhd: outermost module for the Micro-PET

- pinoutSpartan14a.ucf: Pinout definition for Ultra-CPU and Ulti-PET
- pinoutUPet30b.ucf: Pinout definition for the Micro-PET

## Build

The VHDL code is compiled using the latest version of WebISE that still supports the Spartan 6 chips, i.e. version 14.7.
It can still be downloaded from the Xilinx website.

Note that you need to create separate builds for the Micro-PET on one side, and the Ultra-CPU and Ulti-PET on the other side
due to their minimally different pinout definitions and I/O select outputs.

The information on the setup, [build file](Build.md) is largely outdated and only kept for reference (for a while).
At this time, for each PCB (micropet, ultracpu, and ultipet), and sometimes different versions of a PCB, there is a WebISE .xise project file.
This file can be opened by the WebISE tool and is completely setup for the respective PCB, you just need to generate the programming file.
You can program the programming file to a connected PCB using the Xilinx programmer, if you want to quickly test some changes.
The "mkbins.sh" shell script then converts the output to a bin file that can be programmed into the Flash PROM used to boot the FPGA.

## Theory of Operation

Some notes on how the timing is generated etc can be found in the [theory file](Theory.md).


