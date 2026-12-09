"""Name the functions behind a profiling ROM's samples (make -f port/n64/Makefile N64_PROF='70,130').

Reads the [prof] lines of build/n64/ares_out.log (tools/n64/ares_run.ps1) and the ELF's symbols, through the
toolchain container's nm, and prints the busiest functions with their share of the samples, then who called
memset, memcpy and memcmp with how many bytes (the profiling ROM wraps them).

    python tools/n64/prof_report.py [log] [how many]
"""
import bisect
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def symbols():
    """(address, name) of every function in the ELF, sorted"""
    out = subprocess.run(
        ["docker", "run", "--rm", "-v", ROOT + ":/work", "-w", "/work", "n64hm-libdragon", "sh", "-c",
         "$N64_INST/bin/mips64-elf-nm -n build/n64/obj/HotelMario.elf"],
        capture_output=True, text=True, check=True, env=dict(os.environ, MSYS_NO_PATHCONV="1")).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "tTwW":
            syms.append((int(parts[0], 16) & 0xFFFFFFFF, parts[2]))
    syms.sort()
    return syms


def main():
    log = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "n64", "ares_out.log")
    top = int(sys.argv[2]) if len(sys.argv) > 2 else 60
    hits, total, rest, lib = {}, 0, 0, []
    with open(log, errors="replace") as f:
        for line in f:
            m = re.match(r"\[prof\] samples (\d+) outside (\d+)", line)
            if m:
                total = int(m.group(1))
                continue
            m = re.match(r"\[prof\] rest (\d+)", line)
            if m:
                rest = int(m.group(1))
                continue
            m = re.match(r"\[prof\] lib (.) from ([0-9a-f]{8}) (\d+) calls (\d+) bytes", line)
            if m:
                lib.append((m.group(1), int(m.group(2), 16), int(m.group(3)), int(m.group(4))))
                continue
            m = re.match(r"\[prof\] ([0-9a-f]{8}) (\d+)", line)
            if m:
                hits[int(m.group(1), 16)] = int(m.group(2))
    if not total:
        sys.exit("no [prof] lines in " + log)
    syms = symbols()
    addrs = [a for a, _ in syms]
    per = {}
    for a, n in hits.items():
        i = bisect.bisect_right(addrs, a) - 1
        name = syms[i][1] if i >= 0 else "?"
        per[name] = per.get(name, 0) + n
    print("%d samples; %.1f%% in pieces too small to list" % (total, 100.0 * rest / total))
    for name, n in sorted(per.items(), key=lambda kv: -kv[1])[:top]:
        print("%6.2f%%  %s" % (100.0 * n / total, name))
    if lib:
        print("memset (s), memcpy (c), memcmp (m) by caller:")
        what = {"s": "memset", "c": "memcpy", "m": "memcmp"}
        for w, a, calls, nbytes in sorted(lib, key=lambda e: -e[3]):
            i = bisect.bisect_right(addrs, a) - 1
            print("%10d bytes %8d calls  %s from %s" % (nbytes, calls, what.get(w, w), syms[i][1] if i >= 0 else "?"))


if __name__ == "__main__":
    main()
