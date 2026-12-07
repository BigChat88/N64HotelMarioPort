"""Second step of packing a real-time file for the N64: group the records rtzconv wrote into chunks of sectors and
compress each chunk with raw deflate (port/n64/inflate.c undoes it), so the N64 can start reading anywhere a chunk starts.

Usage: python -I tools/n64/pack.py <in.sec> <out.rtz>

.rtz layout (big-endian, like the N64):
  "RTZ1"  u32 sectors  u32 chunk_sectors  u32 chunks  u32 offset[chunks + 1] (from the file's start)
  then each chunk: raw deflate stream of its records (subheader 4, kind 1, length 2, payload), as rtzconv wrote them;
  u32 before each block = its size once decompressed.
"""
import struct
import sys

import zlib

CHUNK = 16


def read_records(path):
    data = open(path, "rb").read()
    i, recs = 0, []
    while i < len(data):
        n = struct.unpack_from(">H", data, i + 5)[0]
        recs.append(data[i:i + 7 + n])
        i += 7 + n
    return recs


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    recs = read_records(sys.argv[1])
    chunks = []
    for c in range(0, len(recs), CHUNK):
        raw = b"".join(recs[c:c + CHUNK])
        z = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
        chunks.append(struct.pack(">I", len(raw)) + z.compress(raw) + z.flush())
    head = 16 + 4 * (len(chunks) + 1)
    offs, at = [], head
    for c in chunks:
        offs.append(at)
        at += len(c)
    offs.append(at)
    with open(sys.argv[2], "wb") as f:
        f.write(b"RTZ1" + struct.pack(">III", len(recs), CHUNK, len(chunks)))
        f.write(struct.pack(f">{len(offs)}I", *offs))
        for c in chunks:
            f.write(c)
    print(f"{sys.argv[2]}: {len(recs)} sectors in {len(chunks)} chunks, {at / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
