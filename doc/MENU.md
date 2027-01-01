
# Emulator menu

Ctrl-P stops the emulation and opens the emulator menu, both in the terminal and
in the display window. It works from either of them: whatever has the keyboard
focus can open the menu and select an entry.

`-e <char>` (or `--escape-char=<char>`) selects another key, e.g. `-e o` for Ctrl-O.
The emulated machine does not see this key.

| Key | |
|---|---|
| t | trace mode on / off (output in the log file) |
| h | `xupet`: hardware options, see below |
| k | key repeat in the display window: off, cursor keys, all keys (`-k` at the start, not in `xcbm64`) |
| u | `xupet` with `-U`: switch the keys between USB and PET keyboard |
| d | `xupet` with `-U`: disconnect / connect the USB port |
| f | full screen on / off, only with a display window (`-f` at the start) |
| c | continue the emulation, also with Ctrl-P or Escape |
| m | machine language monitor |
| r | restart the emulator with the current settings |
| z | reset only the emulated CPU, the memory is kept |
| s | save the system options |
| l | load (restore) the saved system options |
| R | reset the settings to the defaults |
| x | exit the emulator |

Entries can also be selected with the cursor keys and Return. The settings show
their current value, and the menu stays open when they are changed.

In the hardware options, `r` restarts the emulator as well, and Escape goes back to the
main menu.

## Saved options

`s` saves these system options, and `l` restores them from the file:

- the hardware options (`-H`, `xupet` only), except for `RTC=`
- the breakpoints, enabled and disabled ones
- the trace mode (`-t`)
- the key that opens the menu (`-e`)
- the key repeat (`-k`)
- full screen (`-f`)

At the next start, they are loaded before the command line is evaluated. So an
option on the command line overrides the saved one, but only for this run - unless
the options are saved again. E.g. after `xupet -H EXTRAM` and `s`, the extended RAM is
there at each start, until it is disabled with `-H -EXTRAM` or in the menu, and saved.

Hardware changed in the menu is used after a restart, as most of it can only be set up
when the emulator starts. The menu shows `(after restart)` where the setting differs
from the running machine.

`r` restarts the emulator with the same command line, but with the current settings,
even if they are not saved. For this restart, they override the saved options and the
command line.

`R` sets all of these options to their defaults, i.e. it also deletes the breakpoints.
The file does not change until the options are saved, so `l` brings them back.

As `-t` toggles the trace mode, it switches it off when it has been saved as on.

The file is `~/.config/xcbm/<emulator>.conf` (or in `$XDG_CONFIG_HOME`), with
`upet`, `pet`, `csa` or `c64` as name. It is a text file with the names of the
command line options. `--config=<file>` uses another file, and `--no-config` ignores
the saved options for this run.

Paths, ROMs and the devices plugged in with `-U` are not saved.

## Monitor

The monitor also runs in the terminal and in the display window at the same time.
All output goes to both, and commands can be entered in either of them.

In the window, these keys are available:

| Key | |
|---|---|
| cursor left / right, Home, End, Backspace, Delete | edit the line |
| cursor up / down | previous commands |
| Page up / down | scroll back in the output (up to 2000 lines) |
| Escape | clear the line |
| Ctrl-P | leave the monitor, same as the command `c` |

An empty line repeats the last command, e.g. to show the next part of the memory.

Breakpoints:

| Command | |
|---|---|
| `break <addr> [<name>]` | set a breakpoint in the current bank |
| `break` | list all breakpoints with their numbers |
| `disable <n>... \| all` | disable breakpoints, but keep them in the list |
| `enable <n>... \| all` | enable them again |
| `delete <n>... \| all` | delete them |
| `step [<n>]` | execute one or n instructions |

The emulation stops before the instruction at the breakpoint is executed. The
monitor then opens by itself, and shows the registers and the next instruction, as
it does after `step`. Breakpoint numbers do not change when others are deleted.

In `xupet`, breakpoints in the `cpu` bank are for the CPU address, including the bank
byte (e.g. `break 12345`), and those in the `ram` bank for the RAM page mapped at that
address.

## Implementation

| File (in `src`) | |
|---|---|
| `config.c` | the content of the menu. More entries can be added with `config_register_cmds()`, and more saved options with `config_register_saved()` |
| `menu.c` | the menu screen, its display in the terminal, and the console for the monitor |
| `sdl/sdlmenu.c` | the display in the window |
| `sdl/menufont.h` | the font for the window |

The window uses its own font and pixel buffer, so the menu is always readable,
even when the emulated machine has changed its character set, colours or video
mode. The video memory and the framebuffer are not touched.

`make test-menu` in `src` runs the tests.
