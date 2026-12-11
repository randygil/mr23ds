#!/usr/bin/env python3
"""Reads files out of the data.bin of Monster Rancher 1 & 2 DX (your own copy):
a zip with no central directory whose entries have the classic zip cipher.

   dxzip.py find <data.bin> <exe or dll> [...]   looks for the password among the strings of the program
   dxzip.py list <data.bin>
   dxzip.py get <data.bin> <password> <out dir> <name prefix> [...]"""
import os
import re
import struct
import sys
import zlib

CRC = [0] * 256
for _i in range(256):
    _c = _i
    for _ in range(8):
        _c = (_c >> 1) ^ 0xEDB88320 if _c & 1 else _c >> 1
    CRC[_i] = _c


def entries(path):
    out = []
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        off = 0
        while off + 30 <= size:
            f.seek(off)
            h = f.read(30)
            if h[:4] != b"PK\x03\x04":
                break
            ver, flag, meth, tm, dt, crc, cs, us, nl, el = struct.unpack("<HHHHHIIIHH", h[4:])
            name = f.read(nl).decode("utf-8", "replace")
            out.append(dict(name=name, flag=flag, meth=meth, time=tm, crc=crc, csize=cs, size=us, data=off + 30 + nl + el))
            off += 30 + nl + el + cs
    return out


def keys_of(password):
    k0, k1, k2 = 0x12345678, 0x23456789, 0x34567890
    for ch in password:
        k0 = (k0 >> 8) ^ CRC[(k0 ^ ch) & 255]
        k1 = ((k1 + (k0 & 255)) * 134775813 + 1) & 0xFFFFFFFF
        k2 = (k2 >> 8) ^ CRC[(k2 ^ (k1 >> 24)) & 255]
    return k0, k1, k2


def strings_of(b):
    """the printable strings of a program, ASCII and UTF-16"""
    out = set(re.findall(rb"[\x21-\x7e]{4,64}", b))
    out |= {w.replace(b"\0", b"") for w in re.findall(rb"(?:[\x21-\x7e]\x00){4,64}", b)}
    return out


def decrypt(data, keys):
    k0, k1, k2 = keys
    out = bytearray(len(data))
    crc = CRC
    for i, c in enumerate(data):
        t = k2 | 2
        p = c ^ (((t * (t ^ 1)) >> 8) & 255)
        out[i] = p
        k0 = (k0 >> 8) ^ crc[(k0 ^ p) & 255]
        k1 = ((k1 + (k0 & 255)) * 134775813 + 1) & 0xFFFFFFFF
        k2 = (k2 >> 8) ^ crc[(k2 ^ (k1 >> 24)) & 255]
    return bytes(out)


def read(path, e, keys):
    with open(path, "rb") as f:
        f.seek(e["data"])
        raw = f.read(e["csize"])
    if e["flag"] & 1:
        raw = decrypt(raw, keys)[12:]
    if e["meth"] == 8:
        raw = zlib.decompress(raw, -15)
    if zlib.crc32(raw) != e["crc"]:
        raise ValueError("bad checksum: " + e["name"])
    return raw


def main():
    cmd, path = sys.argv[1], sys.argv[2]
    es = entries(path)
    if cmd == "list":
        for e in es:
            print(e["size"], e["name"])
    elif cmd == "find":
        small = sorted((e for e in es if e["flag"] & 1 and e["size"] > 16), key=lambda e: e["csize"])[:3]
        heads = []
        with open(path, "rb") as f:
            for e in small:
                f.seek(e["data"])
                heads.append((f.read(12), (e["time"] >> 8) if e["flag"] & 8 else (e["crc"] >> 24)))
        seen = set()
        for prog in sys.argv[3:]:
            b = open(prog, "rb").read()
            cands = set(re.findall(rb"[\x21-\x7e]{4,64}", b))
            cands |= {w.replace(b"\0", b"") for w in re.findall(rb"(?:[\x21-\x7e]\x00){4,64}", b)}
            for c in cands - seen:
                k = keys_of(c)
                if all(decrypt(h, k)[11] == chk for h, chk in heads):
                    try:
                        read(path, small[0], k)
                    except Exception:
                        continue
                    print("password:", c.decode())
                    return
            seen |= cands
        print("not among the strings of", sys.argv[3:])
    elif cmd == "get":
        keys = keys_of(sys.argv[3].encode())
        out, pre = sys.argv[4], tuple(sys.argv[5:])
        n = 0
        for e in es:
            if e["name"].endswith("/") or (pre and not e["name"].startswith(pre)):
                continue
            p = os.path.join(out, e["name"])
            os.makedirs(os.path.dirname(p), exist_ok=True)
            open(p, "wb").write(read(path, e, keys))
            n += 1
        print(n, "files")


if __name__ == "__main__":
    main()
