# Hotel Mario 64

A port of **Hotel Mario** (Philips CD-i, 1994) to the Nintendo 64. It runs the game's own 68000 program, statically
recompiled to C by [HotelMario-Decomp](https://github.com/antonretro/HotelMario-Decomp), on top of an N64 runtime built
with [libdragon](https://github.com/n64brew/libdragon) (the open-source N64 homebrew SDK). A build tool turns your own
disc image into a runnable `.z64`.

No copyrighted game data is in this repository, and none is in its Releases: the recompiled program, the video,
the music and the levels all come from the disc image you supply, on your own machine.

## What you need to play

* An **[Expansion Pak](https://en.wikipedia.org/wiki/Nintendo_64_accessories#Expansion_Pak)** (8 MB of RAM in all),
  on real hardware or the equivalent option in your emulator. The game won't boot without one.
* A flashcart that takes **64 MB ROMs** on real hardware. Saves (saved games and high scores) go to the cartridge's
  EEPROM 16K, already set in the ROM header.

## The disc image you need

A **legally obtained copy of Hotel Mario (Europe)** for the CD-i, as a raw `.bin` image (2352 bytes a sector, the
`.bin` of a `.bin`/`.cue` pair). The build checks it:

| Release | SHA-1 of the `.bin` | Supported |
|---|---|---|
| Hotel Mario (Europe) | `8d671f7bc729ed8d6a07d1d40ba48cbc9530bd30` | yes |
| Hotel Mario (USA) (Beta) (1993-11-23) | `183b2efd1f5b926757a8fb514cc861fdf7a244c5` | not yet |

## How to build the ROM

You need **[Python 3.8+](https://www.python.org/downloads/)** on your `PATH` (`python --version`) and, the first time,
an internet connection.

1. Grab the latest [Release](../../releases) and unzip it.
2. Put your disc image (`.bin`) in `gamedata/`.
3. Build it:
   * **Windows:** double-click `build.cmd` (or run it from a terminal).
   * **Linux (x86-64):** install libdragon's N64 compiler once, then run `./build.sh`:
     ```sh
     wget https://github.com/DragonMinded/libdragon/releases/download/toolchain-continuous-prerelease/gcc-toolchain-mips64-x86_64.deb
     sudo apt install ./gcc-toolchain-mips64-x86_64.deb
     ```
4. Wait for `OK -> output/HotelMario.z64` (a few minutes the first time, mostly compiling the recompiled game).

What it does, in `tools/pack_rom.py`:

1. checks your disc image and extracts its files (`build/eu/fs`)
2. recompiles the game's 68000 program into C (`build/recomp`, with the
   [capstone](https://www.capstone-engine.org/) disassembler, installed into `build/pydeps`)
3. packs the game's files for the cartridge: the real-time files deflated, the music in a compact form so the whole
   game fits in 64 MB (`build/n64/fs`)
4. on Windows, downloads [libdragon's N64 compiler](https://github.com/DragonMinded/libdragon/releases/tag/toolchain-continuous-prerelease)
   into `build/toolchain` (about 100 MB, once)
5. compiles and links with libdragon (`sdk/`, built by CI), and makes the ROM

Options:

```sh
python tools/pack_rom.py --disc "D:/Discs/Hotel Mario.bin"   # a disc image elsewhere
python tools/pack_rom.py --toolchain C:/libdragon            # a toolchain you already have (or set N64_INST)
python tools/pack_rom.py --clean                             # compile everything again
```

**The ROM holds the game from your disc. It is for your own use only: do not share it.**

## Controls

The CD-i used a pointer (a thumbpad or mouse) with two buttons, so the N64 controller drives a pointer:

| N64 controller | CD-i |
|---|---|
| Analog stick | Move the pointer (the speed follows how far you push) |
| D-pad | Move the pointer at a fixed speed |
| A | Button 1 (select, skip the intro) |
| B | Button 2 |
| START + Z | Show or hide the status line (pictures per second) |


## Building from source

Clone with the submodules (libdragon and the [Musashi](https://github.com/kstenerud/Musashi) 68000 core):

```sh
git clone --recurse-submodules https://github.com/BigChat88/N64HotelMarioPort.git
```

A plain checkout has no `sdk/` (CI builds it into each Release). Either:

* **With Docker** (any OS): `python tools/build_n64.py` builds libdragon's toolchain image from `libdragon/` once,
  then runs `make -f port/n64/Makefile` in it. It needs your disc's files extracted first:
  `python tools/cdi_fs.py extract gamedata/<your .bin> build/eu/fs`, plus `pip install capstone`.
* **On Linux**, build the SDK yourself with libdragon's toolchain in `/opt/libdragon`, then use `build.sh`:
  `N64_INST=/opt/libdragon bash tools/ci/make_sdk.sh` (needs `gcc`, `g++`, `make` and, for the Windows tools,
  `mingw-w64`).

Test options of `port/n64/Makefile` (`make -f port/n64/Makefile N64_SHOTS=20,40` and so on):

| Option | Effect |
|---|---|
| `N64_SHOTS=20,40` | write the picture to the log at those seconds; `tools/n64/log_shots.py` turns them into PNGs |
| `N64_INPUT='30000:b1~600,...'` | play an input script instead of the controller (`port/inputscript.c`) |
| `N64_TRACE=1` | the runtime's trace log |
| `N64_CHECK=1` | decode every line the display keeps again, and log those that changed unseen |

`tools/n64/ares_run.ps1 -Seconds 40` runs `build/n64/HotelMario.z64` in ares and prints the port's log.

## Credits

* [HotelMario-Decomp](https://github.com/antonretro/HotelMario-Decomp) by antonretro: the static recompiler, the
  OS-9 / CD-RTOS runtime and the CD-i display code this port is built on.
* [libdragon](https://github.com/n64brew/libdragon): the N64 SDK and toolchain.
* [Musashi](https://github.com/kstenerud/Musashi) by Karl Stenerud (MIT): the 68000 interpreter.
* Hotel Mario is property of Nintendo and Philips. It is not included here.

## License

The N64 port's own code (`port/n64/`, `tools/pack_rom.py`, `tools/ci/`, `tools/n64/`, `tools/build_n64.py`, the
build scripts and the workflow) is under the MIT License (see [LICENSE](LICENSE)).

The runtime and tools that come from [HotelMario-Decomp](https://github.com/antonretro/HotelMario-Decomp)
(`port/*.c`, `port/*.h`, `port/release/`, `tools/recomp.py`, `tools/cdi_fs.py`, `tools/stb.py`, `tools/build_port.py`)
belong to their author, who has not stated a license yet; they are not covered by this project's license.

[libdragon](https://github.com/n64brew/libdragon) is under the Unlicense and
[Musashi](https://github.com/kstenerud/Musashi) under the MIT License. Hotel Mario is property of Nintendo and Philips
and is not included.

## AI Note

The application was developed using AI. I'm just an enthusiast who wanted to create interesting projects. In this case, how it was achieved is not relevant to me.
