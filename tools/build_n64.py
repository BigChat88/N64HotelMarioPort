"""Build the N64 port: output/HotelMario.z64 (and output/README.md), with libdragon (n64brew/libdragon) in Docker.

Usage: python -I tools/build_n64.py [--pack-only] [--libdragon <checkout>]

Steps:
  1. the recompiled game (build/recomp, tools/recomp.py; needs pip install capstone) and Musashi
  2. the cartridge's files (build/n64/fs): each real-time file packed by tools/n64/rtzconv.c and tools/n64/pack.py
     (music made compact, everything deflated), the other files copied. From build/eu/fs, extracted from YOUR disc
     by tools/pack_rom.py (or: python tools/cdi_fs.py extract <your .bin> build/eu/fs).
  3. Docker images: n64hm-toolchain (libdragon's own Dockerfile) and n64hm-libdragon (port/n64/Dockerfile)
  4. make -f port/n64/Makefile inside the container
  5. the ROM and port/n64/README.md copied to output/

libdragon is expected in libdragon/ at the root (git clone https://github.com/n64brew/libdragon).

The ROM holds the game from your own disc: keep it to yourself.
"""
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FS_IN = os.path.join(ROOT, "build", "eu", "fs")
N64 = os.path.join(ROOT, "build", "n64")
OUTPUT = os.path.join(ROOT, "output")
FS_OUT = os.path.join(N64, "fs")
CC = os.environ.get("CC", "gcc")


def newer(target, *sources):
    return not os.path.exists(target) or os.path.getmtime(target) < max(os.path.getmtime(s) for s in sources)


def pack(conv=None):
    """build/eu/fs -> build/n64/fs. conv: a ready rtzconv (a Release's sdk/), else it is compiled with CC"""
    if not os.path.exists(os.path.join(FS_IN, "cdi_hotel")):
        sys.exit("build/eu/fs is empty: run tools/pack_rom.py with your disc image first")
    tools = os.path.join(N64, "tools")
    os.makedirs(tools, exist_ok=True)
    os.makedirs(FS_OUT, exist_ok=True)
    os.makedirs(os.path.join(N64, "sec"), exist_ok=True)
    src = [os.path.join(ROOT, "tools", "n64", "rtzconv.c"), os.path.join(ROOT, "port", "n64", "xa_codec.c")]
    if conv and not os.path.exists(conv):
        conv = None
    if not conv:
        conv = os.path.join(tools, "rtzconv.exe" if os.name == "nt" else "rtzconv")
    if conv.startswith(tools) and newer(conv, *src, os.path.join(ROOT, "port", "n64", "xa_codec.h")):
        subprocess.run([CC, "-O2", "-o", conv] + src + ["-lm"], check=True)
    for f in sorted(glob.glob(os.path.join(FS_IN, "*"))):
        name = os.path.basename(f)
        if name.endswith(".rtf"):
            out = os.path.join(FS_OUT, name[:-4] + ".rtz")
            if newer(out, f, conv, os.path.join(ROOT, "tools", "n64", "pack.py")):
                sec = os.path.join(N64, "sec", name[:-4] + ".sec")
                subprocess.run([conv, f, sec], check=True, stdout=subprocess.DEVNULL)
                subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "n64", "pack.py"), sec, out],
                               check=True)
        elif newer(os.path.join(FS_OUT, name), f):
            shutil.copy(f, FS_OUT)
    total = sum(os.path.getsize(f) for f in glob.glob(os.path.join(FS_OUT, "*")))
    print(f"cartridge files: {total / (1 << 20):.1f} MB in build/n64/fs")


def docker_images(libdragon):
    have = subprocess.run(["docker", "images", "-q", "n64hm-toolchain"], capture_output=True, text=True).stdout.strip()
    if not have:
        print("building the libdragon toolchain image (once; this takes a while)")
        subprocess.run(["docker", "build", "-t", "n64hm-toolchain", libdragon], check=True)
    print("building libdragon")
    subprocess.run(["docker", "build", "-t", "n64hm-libdragon", "-f", os.path.join(ROOT, "port", "n64", "Dockerfile"),
                    libdragon], check=True)


def main():
    args = sys.argv[1:]
    libdragon = os.path.join(ROOT, "libdragon")
    if "--libdragon" in args:
        libdragon = args[args.index("--libdragon") + 1]
    table = os.path.join(ROOT, "build", "recomp", "recomp_table.c")
    if newer(table, os.path.join(ROOT, "tools", "recomp.py")):     # missing, or the recompiler changed since
        subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "recomp.py")], check=True, cwd=ROOT)
    if not os.path.exists(os.path.join(ROOT, "tools", "ext", "Musashi", "m68kops.c")):
        sys.exit("Musashi missing or not generated: run tools/build_port.py first")
    pack()
    if "--pack-only" in args:
        return
    docker_images(libdragon)
    subprocess.run(["docker", "run", "--rm", "-v", f"{ROOT}:/work", "-w", "/work", "n64hm-libdragon",
                    "make", "-f", "port/n64/Makefile", f"-j{os.cpu_count() or 4}"], check=True)
    os.makedirs(OUTPUT, exist_ok=True)
    rom = os.path.join(OUTPUT, "HotelMario.z64")
    shutil.copy(os.path.join(N64, "HotelMario.z64"), rom)
    shutil.copy(os.path.join(ROOT, "port", "n64", "README.md"), os.path.join(OUTPUT, "README.md"))
    print("built", rom, os.path.getsize(rom) // (1 << 20), "MB")


if __name__ == "__main__":
    main()
