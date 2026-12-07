#!/usr/bin/env sh
# build.sh -- build the Hotel Mario N64 ROM on Linux (x86-64).
#
#   1. install libdragon's N64 compiler once (it goes to /opt/libdragon):
#        wget https://github.com/DragonMinded/libdragon/releases/download/toolchain-continuous-prerelease/gcc-toolchain-mips64-x86_64.deb
#        sudo apt install ./gcc-toolchain-mips64-x86_64.deb
#   2. put your Hotel Mario (Europe) CD-i disc image, a raw .bin, in gamedata/
#   3. ./build.sh        -> output/HotelMario.z64
#
# Options are passed to tools/pack_rom.py, e.g. ./build.sh --disc "/path/to/Hotel Mario.bin"
set -e
cd "$(dirname "$0")"
exec python3 tools/pack_rom.py "$@"
