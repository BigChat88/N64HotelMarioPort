"""Build build/port/hotel_pak.exe: the PC port reading the N64's packed files (build/n64/fs) through
port/n64/discpak.c, to test the cartridge's data path (inflate, rebuilt sectors, music expansion) on the PC.

Needs the PC port built once (tools/build_port.py: build/recomp, Musashi, SDL2) and build/n64/fs filled
(tools/build_n64.py --pack-only).
"""
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
GCC = os.environ.get("CC", r"C:\mingw64\bin\gcc.exe")
OUT = os.path.join(ROOT, "build", "port", "pak")
MUSASHI = os.path.join(ROOT, "tools", "ext", "Musashi")
SDL = os.path.join(ROOT, "tools", "ext", "SDL2-2.32.10", "x86_64-w64-mingw32")
N64 = os.path.join(ROOT, "port", "n64")


def main():
    small = "--small" in sys.argv      # the N64's memory layout and code paths (port/n64/pc_small_prefix.h)
    out_dir = OUT + ("_small" if small else "")
    os.makedirs(out_dir, exist_ok=True)
    game = sorted(glob.glob(os.path.join(ROOT, "build", "recomp", "*.c")))
    if not game:
        sys.exit("build/recomp is empty: run tools/build_port.py first")
    runtime = sorted(glob.glob(os.path.join(ROOT, "port", "*.c")))
    musashi = [os.path.join(MUSASHI, f) for f in ("m68kcpu.c", "m68kops.c", "m68kdasm.c",
                                                   os.path.join("softfloat", "softfloat.c"))]
    pak = [os.path.join(N64, f) for f in ("discpak.c", "inflate.c", "xa_codec.c")]
    if "--small" in sys.argv:
        pak.append(os.path.join(N64, "memwatch.c"))
    base = ["-O1", "-w", "-I" + os.path.join(ROOT, "port"), "-I" + N64, "-I" + MUSASHI,
            '-DMUSASHI_CNF="musashi_conf.h"', "-I" + os.path.join(SDL, "include", "SDL2"),
            '-DDISCPAK_ROOT="build/n64/fs/"', "-DDISCPAK_PASS_WRITES"]
    if small:
        base += ["-DN64", "-include", os.path.join(N64, "pc_small_prefix.h")]
    prefixed = base + ["-include", os.path.join(N64, "pc_pak_prefix.h")]
    objs = []
    for s, flags in [(s, base) for s in game + musashi] + [(s, prefixed) for s in runtime] + \
                    [(s, base + ["-DDISCPAK_IMPL"]) for s in pak]:
        o = os.path.join(out_dir, os.path.basename(s)[:-2] + ".o")
        newest = max(os.path.getmtime(x) for x in [s] + glob.glob(os.path.join(N64, "*.h")) +
                     glob.glob(os.path.join(ROOT, "port", "*.h")))
        if not os.path.exists(o) or os.path.getmtime(o) < newest:
            subprocess.run([GCC, "-c"] + flags + [s, "-o", o], check=True)
        objs.append(o)
    exe = os.path.join(ROOT, "build", "port", "hotel_pak_small.exe" if small else "hotel_pak.exe")
    subprocess.run([GCC] + objs + ["-L" + os.path.join(SDL, "lib"), "-lSDL2", "-lole32", "-lshell32", "-o", exe],
                   check=True)
    print("built", exe)


if __name__ == "__main__":
    main()
