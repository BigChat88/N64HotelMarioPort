# Hotel Mario for the Nintendo 64

`HotelMario.z64` is a port of *Hotel Mario* (Philips CD-i, 1994) to the Nintendo 64. It is built from the
[HotelMario-Decomp](https://github.com/antonretro/HotelMario-Decomp) static recompilation and uses
[libdragon](https://github.com/n64brew/libdragon). The game's data (video, music, levels) comes from your own disc
image, packed into the cartridge.

**The ROM contains the game from your disc. It is for your own use only: do not share it.**

## Requirements

- **Expansion Pak (8 MB) required.** The port does not fit in the console's base 4 MB.
- 64 MB cartridge, EEPROM 16K save type (already set in the ROM header).
- Tested in the [ares](https://ares-emu.net/) emulator (v148). Not yet tested on real hardware or a flash cart.

## Running it in ares

Load **Nintendo 64**, choose `HotelMario.z64`, or from a terminal:

```
ares.exe --system "Nintendo 64" HotelMario.z64
```

## Controls

The CD-i used a pointer (thumbstick or mouse) with two buttons, so the N64 controller drives a pointer:

| N64 controller      | CD-i                                              |
|---------------------|---------------------------------------------------|
| Analog stick        | Move the pointer (speed follows how far you push) |
| D-pad               | Move the pointer at a fixed speed                 |
| A                   | Button 1 (select, skip the intro)                 |
| B                   | Button 2                                          |
| START + Z           | Show or hide the status line (pictures per second)|

## Saves

Saved games and high scores (the CD-i's NVRAM) are kept in the cartridge's EEPROM.

## Start-up and the end of the game

The cartridge first shows the libdragon logo, then the game's own Philips logo and intro. On the CD-i, the game ends
after the credits (at a game over without continuing, or at the end) and the player goes back to its own menu. On the
N64 the cartridge starts again instead, without the two logos, as it does after RESET.

The libdragon logo images come from the N64brew-GameJam2024 repository (Copyright (c) 2024 N64brew, MIT licence).

## Status

- Working in ares: the Philips logo, the intro video, the title menu and Stage 1 at full game speed, with music.
- Later stages have not been played through on the N64 yet.
- Music is stored in a compact mono form (12.6 kHz) so the whole game fits in 64 MB. It is a little duller than the
  disc's 37.8 kHz stereo.

## Building it again

Put your disc image in `gamedata/` and run `build.cmd` (Windows) or `./build.sh` (Linux) from the project's root, or
`python tools/pack_rom.py`. This writes `output/HotelMario.z64` and this README. See the project's main README for
details.
