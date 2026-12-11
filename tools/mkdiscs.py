#!/usr/bin/env python3
"""Builds assets/discs.txt, the Shrine's list of music CDs, from MusicBrainz (its
core data, disc tables included, is CC0): the official albums of the artists in
tools/disc_artists.txt that have a disc table of contents.

   mkdiscs.py [out] [cache dir]

A line is "Artist - Album<TAB>12 hex digits": what the game takes from a CD, as
the drive gives it in BCD: minute and second of the leadout, of the start of
the second track and of the start of the last one (see runtime/src/cdrom.c).
One request a second, as the service asks; answers are kept in the cache
directory, so a second run only fetches what is missing. With MB_OFFLINE=1
nothing is fetched: the list is made from the cache alone."""
import json, os, sys, time, unicodedata, urllib.parse, urllib.request

sys.stdout.reconfigure(errors="replace")      # names the console cannot show

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "assets", "discs.txt")
CACHE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "..", "build", "mbcache")
API = "https://musicbrainz.org/ws/2/"
UA = "shrine-disc-list/1.0 (builds a static list of album disc tables)"
os.makedirs(CACHE, exist_ok=True)
last = [0.0]


def get(path, key):
    f = os.path.join(CACHE, key + ".json")
    if os.path.exists(f):
        with open(f, encoding="utf-8") as h:
            return json.load(h)
    if os.environ.get("MB_OFFLINE"):       # only what an earlier run fetched
        return None
    for attempt in range(4):
        wait = 1.1 - (time.time() - last[0])
        if wait > 0:
            time.sleep(wait)
        last[0] = time.time()
        try:
            req = urllib.request.Request(API + path, headers={"User-Agent": UA, "Accept": "application/json"})
            with urllib.request.urlopen(req, timeout=30) as r:
                data = json.loads(r.read().decode("utf-8"))
            with open(f, "w", encoding="utf-8") as h:
                json.dump(data, h)
            return data
        except Exception as e:          # the service answers 503 when it is busy
            print("  retry (%s)" % e, flush=True)
            time.sleep(3 + attempt * 5)
    return None


def plain(s):
    """Latin-1 text for the panel's font, or None"""
    s = s.replace("‐", "-").replace("’", "'").replace("‘", "'").replace("“", '"').replace("”", '"')
    s = s.replace("–", "-").replace("—", "-").replace("…", "...").replace("\t", " ")
    try:
        s.encode("latin-1")
        return s.strip()
    except UnicodeEncodeError:
        t = "".join(c for c in unicodedata.normalize("NFKD", s) if not unicodedata.combining(c))
        try:
            t.encode("latin-1")
            return t.strip()
        except UnicodeEncodeError:
            return None


def bcd(n):
    return (n // 10) << 4 | n % 10


def sig(offsets, leadout):
    def ms(o):
        return bcd(min(99, o // 75 // 60)), bcd(o // 75 % 60)
    n = len(offsets)
    t2 = ms(offsets[1]) if n >= 2 else (0, 0)
    return bytes(ms(leadout) + t2 + ms(offsets[-1]))


def main():
    names = [l.strip() for l in open(os.path.join(HERE, "disc_artists.txt"), encoding="utf-8") if l.strip() and not l.startswith("#")]
    out = {}
    for ai, name in enumerate(names):
        key = "a_" + "".join(c if c.isalnum() else "_" for c in name)
        a = get("artist?query=" + urllib.parse.quote('artist:"%s"' % name) + "&limit=1&fmt=json", key)
        if not a or not a.get("artists"):
            if not os.environ.get("MB_OFFLINE"):
                print("%s: not found" % name, flush=True)
            continue
        art = a["artists"][0]
        shown = plain(art["name"]) or plain(name)
        n0 = len(out)
        for page in range(3):
            r = get("release?artist=%s&inc=discids+release-groups&status=official&type=album&limit=100&offset=%d&fmt=json"
                    % (art["id"], page * 100), "r_%s_%d" % (art["id"], page))
            if not r:
                break
            for rel in r.get("releases", []):
                title = plain(rel.get("title", ""))
                if not title or not shown:
                    continue
                media = [m for m in rel.get("media", []) if m.get("discs")]
                total = len(rel.get("media", []))
                for m in media:
                    d = m["discs"][0]
                    if not d.get("offsets"):
                        continue
                    label = "%s - %s" % (shown, title)
                    if total > 1:
                        label += " (CD %d)" % m.get("position", 1)
                    label = label[:76]
                    out.setdefault(label.lower(), (label, sig(d["offsets"], d["sectors"])))
            if len(r.get("releases", [])) < 100:
                break
        print("%d/%d %s: %d discs" % (ai + 1, len(names), shown, len(out) - n0), flush=True)
    rows = sorted(out.values(), key=lambda t: t[0].lower())
    with open(OUT, "w", encoding="latin-1", newline="\n") as f:
        for label, s in rows:
            f.write("%s\t%s\n" % (label, s.hex().upper()))
    print("%d discs -> %s" % (len(rows), OUT))


main()
