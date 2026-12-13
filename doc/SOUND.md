# VIA sound

PET, Micro-PET and CS/A connect the VIA CB2 output to a beeper. The emulator
renders CB2 transitions at the 1 MHz VIA clock rate to 44.1 kHz, signed 16-bit
mono SDL2 audio. SDL2 is loaded at runtime; if the library or an audio device
is unavailable, emulation continues without sound and logs the reason.

These machines run at 100% speed by default so that sound plays at its intended
pitch. The audio device is primed with 50 ms of silence to avoid underruns
while the emulator's speed limiter sleeps. If the emulator cannot keep up with
real time, audio may break up.
