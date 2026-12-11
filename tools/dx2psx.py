#!/usr/bin/env python3
"""Converts a Monster Rancher 2 DX save (bu00/BISLPS-01906NN, 16 KB) into a
PlayStation memory card with the US game's save (BASLUS-00917).

    dx2psx.py <DX save> <template card> <card to write>

The template is any card that holds one US save in its first block: its
directory, title and icon are kept, the game data is replaced.

Both saves hold the same records; DX (built on the Japanese game) has names of
two bytes a character, twenty freezer slots instead of ten and a little more
at the end of each monster.

    DX file                               US block
    0x0200  16 bytes                      0x0200  trainer name, year, month, week
    0x0210  20 freezer slots of 0x20C     0x0218  10 freezer slots of 0x1CC
    0x2B00  ranch data, 0x68C             0x1410  ranch data, 0x660
    0x318C  the monster, 0x20C            0x1A70  the monster, 0x1CC
    0x3FFC  check                         0x1FFC  sum of the bytes before it

What is not certain is marked "guess" below: places where DX has a few bytes
more and the test saves had only zeros on both sides.
"""
import struct
import sys

DX_SLOT, US_SLOT = 0x20C, 0x1CC
NAME_US, NAME_DX = 17, 27       # 12 letters and the end marks; 13 of two bytes and one more


def name(dx):
    """a DX name (two bytes a character, 0xFFFF ends it) as the US game writes it"""
    out = []
    for i in range(0, 24, 2):
        c = dx[i] << 8 | dx[i + 1]
        if c == 0xFFFF:
            break
        k = c - 0xB000
        if 0 <= k < 26:
            out.append(0x0B + k)            # A-Z
        elif 26 <= k < 52:
            out.append(0x25 + k - 26)       # a-z
        elif 0xA2 <= c <= 0xAB:
            out.append(1 + c - 0xA2)        # 0-9
        else:
            out.append(0x00)                # anything else: a space
    return bytes(out) + b"\xFF" * (NAME_US - len(out))


def monster(r, pointer):
    """one record of 0x20C bytes as one of 0x1CC"""
    o = bytearray(US_SLOT)
    o[0:0x164] = r[0:0x164]                     # guess: the 8 bytes DX has more are the last ones before the name
    o[0x164:0x164 + NAME_US] = name(r[0x16C:])
    o[0x178:0x186] = r[0x188:0x196]
    o[0x186:0x1B8] = r[0x196:0x1C8]             # techniques: learned and times used
    o[0x1B8:0x1BC] = pointer                    # where the game keeps the breed's technique table
    o[0x1BC:0x1CC] = r[0x1CC:0x1DC]
    return bytes(o)                             # DX's last 0x30 bytes have no place in the US record


def ranch(b):
    o = bytearray(0x660)
    o[0:6] = b[0:6]
    o[6:6 + NAME_US] = name(b[6:])
    o[0x18:0xF4] = b[0x24:0x100]                # money, items...
    o[0xEF:0x283] = b[0x100:0x294]              # guess: DX is 5 bytes longer somewhere before this
    o[0x284:0x428] = b[0x294:0x438]             # week count, date, prices, what is unlocked
    o[0x428:0x54C] = b[0x438:0x55C]             # guess
    o[0x54C:0x558] = b[0x560:0x56C]             # guess
    for k in range(3):
        e = b[0x56C + k * 0x60:0x56C + (k + 1) * 0x60]
        u = bytearray(0x58)
        u[0:0x3C] = e[0:0x3C]
        u[0x3C:0x3C + NAME_US] = name(e[0x3C:]) if e[0x3C:0x3E] != b"\xFF\xFF" else b"\xFF" * NAME_US
        u[0x50:0x58] = e[0x58:0x60]
        o[0x558 + k * 0x58:0x558 + (k + 1) * 0x58] = u
    return bytes(o)


def main():
    dx = open(sys.argv[1], "rb").read()
    card = bytearray(open(sys.argv[2], "rb").read())
    if len(dx) != 0x4000 or dx[:2] != b"SC":
        sys.exit("not a DX save: " + sys.argv[1])
    us = bytearray(card[0x2000:0x4000])
    if card[0x8A:0x96] != b"BASLUS-00917":
        sys.exit("the template's first block is not a US Monster Rancher 2 save")
    pointer = bytes(us[0x1A70 + 0x1B8:0x1A70 + 0x1BC])
    empty = bytes(us[0x218 + 9 * US_SLOT:0x218 + 10 * US_SLOT])

    slots = [dx[0x210 + k * DX_SLOT:0x210 + (k + 1) * DX_SLOT] for k in range(20)]
    used = [k for k in range(20) if struct.unpack_from("<I", slots[k], 4)[0] != 0x2E]
    late = [k for k in used if k >= 10]
    free = [k for k in range(10) if k not in used]
    if len(used) > 10:
        sys.exit("more than ten frozen monsters: the US game has ten slots")
    for k in range(10):
        src = k if k in used else (late.pop(0) if k in free and late else None)
        us[0x218 + k * US_SLOT:0x218 + (k + 1) * US_SLOT] = monster(slots[src], pointer) if src is not None else empty

    rb = dx[0x2B00:0x318C]
    us[0x1410:0x1A70] = ranch(rb)
    us[0x1A70:0x1A70 + US_SLOT] = monster(dx[0x318C:0x318C + DX_SLOT], pointer)
    for i in range(0x1A70 + US_SLOT, 0x1FFC):
        us[i] = 0

    year, = struct.unpack_from("<H", rb, 0x29C)
    week, month = rb[0x2A1], rb[0x2A2]
    us[0x200:0x200 + NAME_US] = name(rb[6:])
    us[0x211:0x214] = b"\0\0\0"
    struct.pack_into("<HBB", us, 0x214, year, month, week)
    struct.pack_into("<I", us, 0x1FFC, sum(us[:0x1FFC]))
    card[0x2000:0x4000] = us
    open(sys.argv[3], "wb").write(card)
    print("year %d, month %d, week %d; frozen monsters %d; money %d" % (year, month, week, len(used), struct.unpack_from("<I", rb, 0x24)[0]))


if __name__ == "__main__":
    main()
