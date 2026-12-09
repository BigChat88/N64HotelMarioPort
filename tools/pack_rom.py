"""Build output/HotelMario.z64 from YOUR Hotel Mario disc image, with no Docker and no make.

Usage: python tools/pack_rom.py [--disc <image.bin>] [--toolchain <dir>] [-j <jobs>] [--clean]

Needs Python 3.8+ and, the first time, an internet connection (the N64 compiler and the capstone Python package are
downloaded into build/). Steps:
  1. find your disc image (gamedata/*.bin, the European release) and check it
  2. extract its files into build/eu/fs                                   (tools/cdi_fs.py)
  3. recompile the game's 68000 program into C, in build/recomp          (tools/recomp.py, needs capstone)
  4. pack the files for the cartridge into build/n64/fs                   (tools/build_n64.py's pack, rtzconv)
  5. compile and link with the N64 compiler and libdragon (sdk/), then make the ROM

sdk/ (libdragon and the host tools, built by CI with tools/ci/make_sdk.sh) comes with each Release. In a plain
checkout without it, set N64_INST to a full libdragon install, or use tools/build_n64.py (Docker).

The ROM holds the game from your own disc: keep it to yourself.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import build_n64  # noqa: E402

WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""
EU_SHA1 = "8d671f7bc729ed8d6a07d1d40ba48cbc9530bd30"
TOOLCHAIN_BASE = "https://github.com/DragonMinded/libdragon/releases/download/toolchain-continuous-prerelease/"
TOOLCHAIN_ZIP = TOOLCHAIN_BASE + "gcc-toolchain-mips64-win64.zip"
TOOLCHAIN_DEB = TOOLCHAIN_BASE + "gcc-toolchain-mips64-x86_64.deb"
BUILD = os.path.join(ROOT, "build")
OBJ = os.path.join(BUILD, "n64", "pack_obj")
MUSASHI = os.path.join(ROOT, "tools", "ext", "Musashi")
TITLE = "Hotel Mario"


def step(text):
    print(f"\n== {text}", flush=True)


def fail(text):
    sys.exit(f"\nerror: {text}")


# ---- the SDK (libdragon + host tools) and the compiler ----

def find_sdk():
    """(include dir, lib dir, host tools dir)"""
    sdk = os.path.join(ROOT, "sdk")
    if os.path.exists(os.path.join(sdk, "mips64-elf", "lib", "libdragon.a")):
        tools = os.path.join(sdk, "bin", "windows" if WINDOWS else "linux")
        return os.path.join(sdk, "mips64-elf", "include"), os.path.join(sdk, "mips64-elf", "lib"), tools
    inst = os.environ.get("N64_INST")
    if inst and os.path.exists(os.path.join(inst, "mips64-elf", "lib", "libdragon.a")):
        return os.path.join(inst, "mips64-elf", "include"), os.path.join(inst, "mips64-elf", "lib"), \
            os.path.join(inst, "bin")
    fail("sdk/ is missing. Use a Release bundle (it has sdk/), set N64_INST to a libdragon install, "
         "or build with Docker: python tools/build_n64.py")


def has_gcc(prefix):
    return prefix and os.path.exists(os.path.join(prefix, "bin", "mips64-elf-gcc" + EXE))


def download(url, dest):
    print(f"downloading {url}", flush=True)
    tmp = dest + ".part"
    with urllib.request.urlopen(url) as r, open(tmp, "wb") as f:
        total, done, shown = int(r.headers.get("Content-Length", 0)), 0, -1
        while True:
            block = r.read(1 << 20)
            if not block:
                break
            f.write(block)
            done += len(block)
            if total and done * 10 // total != shown:
                shown = done * 10 // total
                print(f"  {done >> 20} / {total >> 20} MB", flush=True)
    os.replace(tmp, dest)


def find_toolchain(given):
    local = os.path.join(BUILD, "toolchain")
    for prefix in (given, os.environ.get("N64_INST"), local, "/opt/libdragon"):
        if has_gcc(prefix):
            return prefix
    if given:
        fail(f"no bin/mips64-elf-gcc{EXE} in {given}")
    if not WINDOWS:
        fail("the N64 compiler (libdragon's toolchain) was not found. Install it once with\n"
             f"  wget {TOOLCHAIN_DEB}\n  sudo apt install ./gcc-toolchain-mips64-x86_64.deb\n"
             "(it goes to /opt/libdragon), or pass --toolchain <dir> / set N64_INST.")
    step("the N64 compiler (libdragon's toolchain, about 100 MB, once)")
    os.makedirs(BUILD, exist_ok=True)
    archive = os.path.join(BUILD, "gcc-toolchain-mips64-win64.zip")
    if not os.path.exists(archive):
        download(TOOLCHAIN_ZIP, archive)
    shutil.rmtree(local, ignore_errors=True)
    with zipfile.ZipFile(archive) as z:
        z.extractall(local)
    if not has_gcc(local):
        fail(f"{archive} did not hold bin/mips64-elf-gcc.exe: delete it and try again")
    os.remove(archive)
    return local


# ---- the disc ----

def sha1_file(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def find_disc(given):
    """The European disc image; its check is remembered by size and date, so it is read once"""
    images = [given] if given else sorted(glob.glob(os.path.join(ROOT, "gamedata", "*.bin")))
    if not images:
        fail("no disc image: put your Hotel Mario (Europe) .bin in gamedata/ or pass --disc <file>")
    memo = os.path.join(BUILD, "eu", "disc_ok.txt")
    for img in images:
        if not os.path.exists(img):
            fail(f"{img} not found")
        st = os.stat(img)
        key = f"{os.path.abspath(img)}|{st.st_size}|{int(st.st_mtime)}"
        if os.path.exists(memo) and open(memo).read() == key:
            return img
        print(f"checking {img}", flush=True)
        if sha1_file(img) == EU_SHA1:
            os.makedirs(os.path.dirname(memo), exist_ok=True)
            open(memo, "w").write(key)
            return img
        print("  not the European Hotel Mario disc (raw .bin, 2352 bytes a sector): skipped")
    fail("none of the images is Hotel Mario (Europe), the only release the port supports")


def extract(img):
    fs = os.path.join(BUILD, "eu", "fs")
    stamp = os.path.join(BUILD, "eu", "extracted.txt")
    if os.path.exists(os.path.join(fs, "cdi_hotel")) and os.path.exists(stamp) and \
            open(stamp).read() == open(os.path.join(BUILD, "eu", "disc_ok.txt")).read():
        return
    step("extracting the disc's files")
    subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "cdi_fs.py"), "extract", img, fs], check=True)
    shutil.copy(os.path.join(BUILD, "eu", "disc_ok.txt"), stamp)


# ---- the recompiled game ----

def recompile():
    table = os.path.join(BUILD, "recomp", "recomp_table.c")
    sources = [os.path.join(ROOT, "tools", "recomp.py"), os.path.join(ROOT, "tools", "stb.py"),
               os.path.join(BUILD, "eu", "fs", "cdi_hotel")]
    if not build_n64.newer(table, *sources):
        return
    step("recompiling the game's program (68000 -> C)")
    deps = os.path.join(BUILD, "pydeps")
    env = dict(os.environ, PYTHONPATH=deps + os.pathsep + os.environ.get("PYTHONPATH", ""))
    if subprocess.run([sys.executable, "-c", "import capstone"], env=env, capture_output=True).returncode:
        print("installing the capstone disassembler (Python package) into build/pydeps", flush=True)
        subprocess.run([sys.executable, "-m", "pip", "install", "--quiet", "--target", deps, "capstone"], check=True)
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "recomp.py")], check=True, cwd=ROOT, env=env)


def musashi():
    if not os.path.exists(os.path.join(MUSASHI, "m68kcpu.c")):
        fail("tools/ext/Musashi is missing: git submodule update --init (a Release bundle has it)")
    if os.path.exists(os.path.join(MUSASHI, "m68kops.c")):
        return
    step("Musashi's opcode tables")
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        fail("tools/ext/Musashi/m68kops.c is missing and there is no host C compiler to generate it")
    mk = os.path.join(BUILD, "m68kmake" + EXE)
    os.makedirs(BUILD, exist_ok=True)
    subprocess.run([cc, "-O1", "-o", mk, os.path.join(MUSASHI, "m68kmake.c")], check=True)
    subprocess.run([mk, MUSASHI, os.path.join(MUSASHI, "m68k_in.c")], check=True)


# ---- compile, link, ROM (the same commands as port/n64/Makefile with libdragon's n64.mk) ----

def n64_flags(include):
    return ["-march=vr4300", "-mtune=vr4300", "-mabi=o64", "-I" + include, "-falign-functions=32",
            "-ffunction-sections", "-fdata-sections", "-g", f"-ffile-prefix-map={ROOT}=",
            "-ffast-math", "-ftrapping-math", "-fno-associative-math", "-DN64", "-O2", "-std=gnu17",
            # port/n64/Makefile's COMMON: the upstream code is written for -w on every platform
            "-w", "-fno-strict-aliasing", "-ftrivial-auto-var-init=zero", "-Iport", "-Iport/n64",
            "-Itools/ext/Musashi", '-DMUSASHI_CNF="musashi_conf.h"']


def sources():
    recomp = sorted(glob.glob("build/recomp/*.c"))
    runtime = [f for f in sorted(glob.glob("port/*.c"))
               if os.path.basename(f) not in ("window.c", "audio.c", "gamefiles.c", "display.c")]
    runtime += ["port/n64/" + f for f in ("window_n64.c", "audio_n64.c", "display_n64.c", "discpak.c",
                                          "inflate.c", "xa_codec.c", "intro_n64.c")]
    musashi_src = ["tools/ext/Musashi/m68kcpu.c", "tools/ext/Musashi/m68kops.c",
                   "tools/ext/Musashi/softfloat/softfloat.c"]
    return [(f, ["-Os", "-include", "port/n64/n64_recomp.h"]) for f in recomp] + \
        [(f, ["-include", "port/n64/n64_prefix.h"]) for f in runtime + musashi_src]


def deps_of(dfile):
    """The files a .d (gcc -MMD) lists, or None"""
    try:
        text = open(dfile).read()
    except OSError:
        return None
    text = text.replace("\\\n", " ").replace("\\ ", "\0")
    head, sep, rest = text.partition(": ")
    return [p.replace("\0", " ") for p in rest.split()] if sep else None


def out_of_date(obj, src, flags_file, flags):
    if not os.path.exists(obj) or not os.path.exists(flags_file) or open(flags_file).read() != flags:
        return True
    deps = deps_of(obj[:-2] + ".d")
    if deps is None:
        return True
    t = os.path.getmtime(obj)
    return any(not os.path.exists(d) or os.path.getmtime(d) > t for d in deps + [src])


def compile_all(gcc, include, jobs):
    base = n64_flags(include)
    todo, objs = [], []
    for src, extra in sources():
        obj = os.path.join(OBJ, os.path.splitext(src)[0] + ".o")
        objs.append(obj)
        flags = base + extra
        flags_file = obj[:-2] + ".flags"
        if out_of_date(obj, src, flags_file, "\n".join(flags)):
            todo.append((src, obj, flags, flags_file))
    if not todo:
        return objs
    step(f"compiling {len(todo)} files")

    def one(job):
        src, obj, flags, flags_file = job
        os.makedirs(os.path.dirname(obj), exist_ok=True)
        r = subprocess.run([gcc, "-c", "-MMD"] + flags + ["-o", obj, src], cwd=ROOT, capture_output=True, text=True)
        if r.returncode == 0:
            open(flags_file, "w").write("\n".join(flags))
        return src, r

    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for src, r in pool.map(one, todo):
            print(f"  [CC] {src}", flush=True)
            if r.returncode:
                failed.append(src)
                print(r.stdout + r.stderr)
    if failed:
        fail(f"{len(failed)} file(s) did not compile: {', '.join(failed)}")
    return objs


def run(args, **kw):
    r = subprocess.run(args, cwd=ROOT, **kw)
    if r.returncode:
        fail(f"{os.path.basename(args[0])} failed (exit {r.returncode})")


def rel(path):
    """libdragon's tools join paths with '/' themselves (n64elfcompress put its output at <dir>/<whole input path>
    with Windows paths): give them relative ones with '/'"""
    return os.path.relpath(path, ROOT).replace("\\", "/")


def link_and_pack(toolchain, libdir, tools, objs):
    bin_ = os.path.join(toolchain, "bin")
    elf = rel(os.path.join(OBJ, "HotelMario.elf"))
    step("linking")
    run([os.path.join(bin_, "mips64-elf-g++" + EXE), "-o", elf] + objs +
        ["-lc", "-mabi=o64", "-Wl,-g", "-Wl,-L" + libdir, "-Wl,-ldragon", "-Wl,-lm", "-Wl,-ldragonsys",
         "-Wl,-Tn64.ld", "-Wl,--gc-sections", "-Wl,--wrap", "-Wl,__do_global_ctors",
         "-Wl,-Map=" + os.path.join(OBJ, "HotelMario.map")])
    step("making the ROM")
    tool = lambda name: os.path.join(tools, name + EXE)  # noqa: E731
    for name in ("mkdfs", "n64tool", "n64elfcompress", "ed64romconfig"):
        if not os.path.exists(tool(name)):
            fail(f"{tool(name)} is missing")
    dfs = rel(os.path.join(OBJ, "HotelMario.dfs"))
    run([tool("mkdfs"), dfs, rel(os.path.join(BUILD, "n64", "fs"))], stdout=subprocess.DEVNULL)
    sym = elf + ".sym"                 # symbols for crash reports: worth having, not needed
    r = subprocess.run([tool("n64sym"), elf, sym], cwd=ROOT, env=dict(os.environ, N64_INST=toolchain),
                       capture_output=True, text=True) if os.path.exists(tool("n64sym")) else None
    have_sym = r is not None and r.returncode == 0 and os.path.exists(sym)
    if not have_sym:
        print("  (no symbol file: crash reports will show addresses only)")
    stripped = elf + ".stripped"
    shutil.copy(elf, stripped)
    run([os.path.join(bin_, "mips64-elf-strip" + EXE), "-s", stripped])
    size = os.path.getsize(stripped)
    run([tool("n64elfcompress"), "-o", rel(OBJ), "-c", "1", stripped])
    if os.path.getsize(stripped) >= size:          # it reports some errors with exit code 0
        fail("n64elfcompress did not compress the program")
    z64 = rel(os.path.join(BUILD, "n64", "HotelMario.z64"))
    if os.path.exists(z64):
        os.remove(z64)
    run([tool("n64tool"), "--title", TITLE, "--toc", "--output", z64, "--align", "256", stripped] +
        (["--align", "8", sym] if have_sym else []) + ["--align", "16", dfs])
    run([tool("ed64romconfig"), "--savetype", "eeprom16k", "--regionfree", z64])
    return z64


def main():
    ap = argparse.ArgumentParser(description="Build the Hotel Mario N64 ROM from your own disc image.")
    ap.add_argument("--disc", help="your Hotel Mario (Europe) disc image, a raw .bin (default: gamedata/*.bin)")
    ap.add_argument("--toolchain", help="the libdragon toolchain to use (default: downloaded into build/toolchain)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4, help="compile jobs at once")
    ap.add_argument("--clean", action="store_true", help="compile everything again")
    args = ap.parse_args()
    os.chdir(ROOT)
    if sys.version_info < (3, 8):
        fail("Python 3.8 or newer is needed")
    if args.clean:
        shutil.rmtree(OBJ, ignore_errors=True)

    include, libdir, tools = find_sdk()
    toolchain = find_toolchain(args.toolchain)
    gcc = os.path.join(toolchain, "bin", "mips64-elf-gcc" + EXE)
    print(f"compiler: {gcc}")

    img = find_disc(args.disc)
    extract(img)
    recompile()
    musashi()
    step("packing the game's files for the cartridge")
    build_n64.pack(os.path.join(tools, "rtzconv" + EXE))

    objs = compile_all(gcc, include, max(1, args.jobs))
    z64 = link_and_pack(toolchain, libdir, tools, objs)

    os.makedirs(os.path.join(ROOT, "output"), exist_ok=True)
    rom = os.path.join(ROOT, "output", "HotelMario.z64")
    shutil.copy(z64, rom)
    shutil.copy(os.path.join(ROOT, "port", "n64", "README.md"), os.path.join(ROOT, "output", "README.md"))
    print(f"\nOK -> {os.path.relpath(rom, ROOT)} ({os.path.getsize(rom) >> 20} MB). It holds the game from your "
          "disc: keep it to yourself.")


if __name__ == "__main__":
    main()
