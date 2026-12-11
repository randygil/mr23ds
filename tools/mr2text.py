#!/usr/bin/env python3
"""Monster Rancher 2 (US) text: its encoding, and a scan of a file for strings.

    mr2text.py scan <file> [base]      every string found, as offset<TAB>length<TAB>text

One byte a character, the number of the glyph's cell in the font texture:
0 space, 1-10 digits, 11-36 A-Z, 37-62 a-z, then punctuation. 0xFF ends a
string; other bytes from 0xF0 up are commands (0xFD is a new line), written
here as {FD}.
"""
import sys

CH = {0: " "}
for i in range(10):
    CH[1 + i] = "0123456789"[i]
for i in range(26):
    CH[11 + i] = chr(65 + i)
    CH[37 + i] = chr(97 + i)
for code, c in ((63, "."), (65, "!"), (66, "?"), (67, "-"), (68, ","), (70, "+"), (72, "/"), (74, "%"), (75, "="),
                (76, "["), (77, "]"), (84, "'"), (85, '"'), (86, ":"), (87, "~"), (90, "("), (91, ")"), (92, "_")):
    CH[code] = c
EN = {c: k for k, c in CH.items()}


def decode(b):
    out = []
    for x in b:
        out.append(CH[x] if x in CH else "{%02X}" % x)
    return "".join(out)


def encode(s):
    out = bytearray()
    i = 0
    while i < len(s):
        if s[i] == "{":
            out.append(int(s[i + 1:i + 3], 16))
            i += 4
        else:
            out.append(EN[s[i]])
            i += 1
    return bytes(out)


def scan(data, min_letters=3):
    """(offset, bytes) of what looks like text: glyph codes and commands up to an 0xFF"""
    i, n = 0, len(data)
    while i < n:
        j = i
        letters = 0
        while j < n:
            x = data[j]
            if x == 0xFF:
                break
            if x < 0x70:
                letters += 37 <= x <= 62
            elif x < 0xF0:
                j = -1
                break
            j += 1
        if j == -1 or j >= n:
            # not a string: skip past the byte that broke it
            k = i
            while k < n and (data[k] < 0x70 or data[k] >= 0xF0) and data[k] != 0xFF:
                k += 1
            i = k + 1
            continue
        if letters >= min_letters and j - i >= 3:
            yield i, data[i:j]
        i = j + 1


if __name__ == "__main__":
    if sys.argv[1] == "scan":
        data = open(sys.argv[2], "rb").read()
        base = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0
        sys.stdout.reconfigure(encoding="utf-8")
        for off, b in scan(data):
            print("%X\t%d\t%s" % (base + off, len(b), decode(b)))
