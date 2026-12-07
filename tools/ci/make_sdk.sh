#!/usr/bin/env bash
# make_sdk.sh - build everything tools/pack_rom.py needs that does not come from the game disc, into sdk/:
#
#   sdk/mips64-elf/include, lib   libdragon (headers, libdragon.a, libdragonsys.a, linker scripts), built from the
#                                 pinned libdragon submodule with the toolchain in $N64_INST
#   sdk/bin/linux, sdk/bin/windows  the host tools: libdragon's n64tool, n64sym, n64elfcompress, ed64romconfig, mkdfs,
#                                 and this port's rtzconv (the music packer), for Linux x86-64 and Windows x64
#   sdk/TOOLCHAIN.txt             the GCC version and libdragon commit it was built with
#   tools/ext/Musashi/m68kops.*   Musashi's generated opcode tables
#
# The game itself (the recompiled 68000 code and the data) is never part of it: that comes from the user's own disc.
#
# Needs: $N64_INST = the libdragon toolchain (e.g. /opt/libdragon from gcc-toolchain-mips64-x86_64.deb), gcc, g++,
# make, and for the Windows tools x86_64-w64-mingw32-gcc/g++.
#
#   N64_INST=/opt/libdragon bash tools/ci/make_sdk.sh [out_dir]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-$ROOT/sdk}"
LD="$ROOT/libdragon"
MUSASHI="$ROOT/tools/ext/Musashi"
JOBS="$(nproc 2>/dev/null || echo 4)"
TOOLS="n64tool n64sym n64elfcompress ed64romconfig mkdfs"

: "${N64_INST:?set N64_INST to the libdragon toolchain (e.g. /opt/libdragon)}"
[ -f "$LD/Makefile" ] || { echo "libdragon missing: git submodule update --init"; exit 1; }
[ -f "$MUSASHI/m68kmake.c" ] || { echo "Musashi missing: git submodule update --init"; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/bin/linux" "$OUT/bin/windows"

echo "== libdragon"
make -C "$LD" -j"$JOBS" install INSTALLDIR="$OUT"

# where libdragon/tools/Makefile leaves each tool
tool_path() {
    case "$1" in
        n64elfcompress) echo "$LD/tools/n64elfcompress/n64elfcompress" ;;
        mkdfs) echo "$LD/tools/mkdfs/mkdfs" ;;
        *) echo "$LD/tools/$1" ;;
    esac
}

echo "== host tools, Linux"
make -C "$LD/tools" clean >/dev/null
make -C "$LD/tools" -j"$JOBS" $TOOLS
for t in $TOOLS; do cp "$(tool_path "$t")" "$OUT/bin/linux/$t"; done
gcc -O2 -o "$OUT/bin/linux/rtzconv" "$ROOT/tools/n64/rtzconv.c" "$ROOT/port/n64/xa_codec.c" -lm

echo "== host tools, Windows"
# Cross-built from Linux the Makefile neither names them .exe nor links them statically (it only does on Windows
# itself, where it also wants MSYS2): -static comes through the environment, so its own "LDFLAGS += -pthread" adds on
make -C "$LD/tools" clean >/dev/null
LDFLAGS="-static" CFLAGS="-include $ROOT/tools/ci/mingw_compat.h" CXXFLAGS="-include $ROOT/tools/ci/mingw_compat.h" \
    make -C "$LD/tools" -j"$JOBS" CC=x86_64-w64-mingw32-gcc CXX=x86_64-w64-mingw32-g++ $TOOLS
for t in $TOOLS; do                        # (mingw's linker adds the .exe itself)
    p="$(tool_path "$t")"
    [ -f "$p.exe" ] && p="$p.exe"
    cp "$p" "$OUT/bin/windows/$t.exe"
done
make -C "$LD/tools" clean >/dev/null
x86_64-w64-mingw32-gcc -O2 -static -o "$OUT/bin/windows/rtzconv.exe" "$ROOT/tools/n64/rtzconv.c" \
    "$ROOT/port/n64/xa_codec.c" -lm

# a Windows tool that needs a DLL Windows doesn't have would fail on the user's PC: refuse to ship it
bad=0
for f in "$OUT"/bin/windows/*.exe; do
    for dll in $(x86_64-w64-mingw32-objdump -p "$f" | sed -n 's/^\s*DLL Name: //p'); do
        case "$(echo "$dll" | tr 'A-Z' 'a-z')" in
            kernel32.dll|msvcrt.dll|ntdll.dll|user32.dll|advapi32.dll|shell32.dll|ws2_32.dll|ucrtbase.dll|api-ms-win-*) ;;
            *) echo "error: $(basename "$f") needs $dll"; bad=1 ;;
        esac
    done
done
[ "$bad" = 0 ]

echo "== Musashi opcode tables"
gcc -O1 -o "$OUT/m68kmake" "$MUSASHI/m68kmake.c"
"$OUT/m68kmake" "$MUSASHI" "$MUSASHI/m68k_in.c"
rm -f "$OUT/m68kmake"

{
    echo "gcc $("$N64_INST/bin/mips64-elf-gcc" -dumpversion)"
    echo "libdragon $(git -C "$LD" rev-parse --short HEAD 2>/dev/null || echo unknown)"
} > "$OUT/TOOLCHAIN.txt"
cat "$OUT/TOOLCHAIN.txt"
ls -l "$OUT"/bin/*
