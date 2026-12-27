# USB

The Micro-PET emulator `xupet` emulates the MAX3421E USB host controller at SPI
device 2, on register level, so that the USB driver in the ROM (usb65) runs
unmodified.

## Options

`-H USB` / `-H -USB`: the chip is on the board, or not. The default is that it
is there, with nothing plugged in.

`-U <device>` (or `--usb=<device>`): plug in a device. Can be used multiple times:

| Device | |
|---|---|
| `kbd` | emulated keyboard |
| `mouse` | emulated mouse |
| `host:046d:c31c` | real USB device with this vendor and product ID (hex) |
| `host:3.7` | real USB device with this bus and device number, see `lsusb` |
| `hub` | use a hub, even with less than two devices |

There is only one USB port, so with two or more devices they are connected
through an emulated hub. This needs a ROM with hub support in the MAX3421E driver
of usb65 (`drivers/host/max3421e.a65`, December 2026). Older ROMs find the hub,
but not the low speed devices behind it.

Example: `xupet -U kbd -U mouse`

USB works in the boot menu and in BASIC 4, not in BASIC 1 and 2. By default, the
driver is loaded for the normal boot options 4, 6 and 8. For the shifted ones,
select the option with the USB keyboard, or enable "USB HID" in the settings.

## Emulated keyboard and mouse

With `-U kbd`, all keys (from the window and from the terminal) go to the USB
keyboard, and the PET keyboard matrix does not see them. Keys are sent by their
position, and the driver in the ROM uses the US layout. There is no key repeat.

Ctrl-P opens the [emulator menu](MENU.md) and is not sent to the USB keyboard.
Use the `-e` option to select another key for the menu.

With `-U mouse`, click into the window to capture the mouse.

| Window | Terminal | |
|---|---|---|
| Ctrl-Alt-U | Ctrl-P u | switch the keys between USB and PET keyboard |
| Ctrl-Alt-G | | capture / release the mouse |
| Ctrl-Alt-D | Ctrl-P d | disconnect / connect the USB port |

## Real USB devices

This is only available on Linux, and needs libusb-1.0 at runtime.

While the emulator runs, the host cannot use the device. So do not use the only
keyboard for this. The device is given back at the end, also when the emulator
is terminated with SIGTERM or SIGHUP, but not with SIGKILL - then plug it in
again.

Access needs a udev rule, e.g. in `/etc/udev/rules.d/70-xupet.rules`:

    SUBSYSTEM=="usb", ATTR{idVendor}=="046d", ATTR{idProduct}=="c31c", MODE="0666"

After `sudo udevadm control --reload`, plug the device in again.

Low and full speed devices are supported, with control, interrupt and bulk
transfers of up to 64 bytes per packet. If the device has been removed, plug it
in, and then use Ctrl-Alt-D twice.

## Implementation

| File (in `src/upet`) | |
|---|---|
| `max3421e.c` | the chip |
| `usbdev.c` | common device functions, the `-U` option |
| `usbhid.c` | emulated keyboard and mouse |
| `usbhub.c` | hub |
| `usbhost.c` | real devices |
| `usbinput.c` | input from window and terminal, hotkeys |

As on the real chip, low speed devices behind the hub need both LOWSPEED and
HUBPRE in the MODE register. The emulated devices answer a control request with
NAK for the first 200 us (`usb_response_time` in `usbdev.c`), so the driver has
to repeat it.

Not emulated: peripheral mode, isochronous transfers, suspend/resume, and the
edge mode of the INT output. INT in level mode is connected to /IRQ.

`make test-usb` in `src` runs the tests. `test_burnin` also has the `-U` option,
and then types its keys on the USB keyboard. Requests to the devices are logged
in `upet.log`.
