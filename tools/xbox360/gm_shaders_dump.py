#!/usr/bin/env python3
"""Dump a data.x360shaders sidecar, to check what the renderer will read.

Usage: gm_shaders_dump.py data.x360shaders
"""
import struct
import sys

MAGIC = b"B360SHDR"


def main(path):
    with open(path, "rb") as f:
        buf = f.read()
    if buf[:8] != MAGIC:
        print("not a sidecar (magic %r)" % buf[:8])
        return 1
    pos = 8
    version, count = struct.unpack_from("<II", buf, pos)
    pos += 8
    print("version %d, %d shader(s), %d bytes" % (version, count, len(buf)))

    def u32():
        nonlocal pos
        v = struct.unpack_from("<I", buf, pos)[0]
        pos += 4
        return v

    def s():
        nonlocal pos
        n = u32()
        v = buf[pos:pos + n].decode("utf-8", "replace")
        pos += n
        return v

    for i in range(count):
        name = s()
        print("\n[%d] %s" % (i, name))
        nattr = u32()
        for _ in range(nattr):
            an = s()
            usage, fmt, off = struct.unpack_from("<III", buf, pos)
            pos += 12
            print("    attr %-16s usage=%d format=%d offset=%d" % (an, usage, fmt, off))
        vs_len = u32()
        vs = buf[pos:pos + vs_len]
        pos += vs_len
        ps_len = u32()
        ps = buf[pos:pos + ps_len]
        pos += ps_len
        print("    vs %d B, ps %d B" % (len(vs), len(ps)))
        vsr, vsn, psr, psn = struct.unpack_from("<IIII", buf, pos)
        pos += 16
        print("    push: vs reg %d x %d, ps reg %d x %d" % (vsr, vsn, psr, psn))
        nunif = u32()
        for _ in range(nunif):
            un = s()
            stage, utype, role, _ = struct.unpack_from("<BBBB", buf, pos)
            pos += 4
            rows, cols, elems, foff = struct.unpack_from("<IIII", buf, pos)
            pos += 16
            stride = u32()
            print("    uniform %-20s stage=%d type=%d role=%d rows=%d cols=%d elems=%d "
                  "floatOffset=%d stride=%d" % (un, stage, utype, role, rows, cols, elems, foff, stride))
        nsamp = u32()
        for _ in range(nsamp):
            sn = s()
            reg = u32()
            print("    sampler %-20s fetchRegister=%d" % (sn, reg))
        nlit = u32()
        for _ in range(nlit):
            stage, _pad = struct.unpack_from("<BB", buf, pos)
            pos += 4
            reg = u32()
            values = struct.unpack_from("<4f", buf, pos)
            pos += 16
            print("    literal stage=%d reg=%d value=%s" % (stage, reg, values))
    if pos != len(buf):
        print("WARNING: %d trailing bytes" % (len(buf) - pos))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else "data.x360shaders"))
