#!/usr/bin/env python3
"""Download the MR2 encyclopedia renders and compose a labeled contact sheet."""
import concurrent.futures
import io
import json
import math
import os
import re
import sys
import time

if sys.path and os.path.abspath(sys.path[0]) == os.path.dirname(os.path.abspath(__file__)):
    sys.path.pop(0)

import requests
from PIL import Image, ImageDraw, ImageFont

API = "https://monster-rancher.fandom.com/api.php"
ENTRY = re.compile(
    r"\|-\s*\n"
    r"\|(?:style=\"color:(red|blue)\"\s*\|)?\s*(\d{3})\s*\n"
    r"\|\s*\[\[([^\]|]+)(?:\|([^\]]+))?\]\]([^\n]*)\s*\n"
    r"\|\s*([^\n]+?)\s*\n"
    r"\|\s*([^\n]+?)\s*(?=\n)"
)


def api(params):
    params = dict(params, format="json")
    for attempt in range(5):
        try:
            response = requests.get(API, params=params, timeout=45)
            response.raise_for_status()
            return response.json()
        except (requests.RequestException, ValueError):
            if attempt == 4:
                raise
            time.sleep(1 + attempt * 2)


def chunks(values, size=40):
    for start in range(0, len(values), size):
        yield values[start:start + size]


def catalog():
    data = api({"action": "parse", "page": "Monster Rancher 2 Encyclopedia", "prop": "wikitext"})
    text = data["parse"]["wikitext"]["*"]
    monsters = []
    for match in ENTRY.finditer(text):
        color, number, page, label, suffix, species, sub = match.groups()
        label = (label or page) + suffix.strip()
        heading = text.rfind("\n==", 0, match.start())
        section = text[heading:text.find("\n", heading + 1)].strip("= \n")
        if section == "Japanese Exclusives":
            continue
        monsters.append({
            "number": int(number),
            "name": label or page,
            "page": page,
            "species": species,
            "sub": sub,
            "section": section,
            "kind": "enemy" if color == "blue" else "special" if color == "red" else "normal",
        })
    if len(monsters) != 408 or len({m["number"] for m in monsters}) != 408:
        raise RuntimeError("Expected the 408 numbered encyclopedia entries, got %d" % len(monsters))
    return monsters


def find_renders(monsters):
    for group in chunks(monsters):
        data = api({"action": "query", "prop": "images", "imlimit": "max", "redirects": 1,
                    "titles": "|".join(m["page"] for m in group)})
        query = data["query"]
        aliases = {}
        for kind in ("normalized", "redirects"):
            for item in query.get(kind, []):
                aliases[item["from"]] = item["to"]
        pages = query["pages"]
        for monster in group:
            title = monster["page"]
            while title in aliases:
                title = aliases[title]
            page = next((p for p in pages.values() if p["title"] == title), None)
            if page is None:
                raise RuntimeError("No images returned for " + monster["page"])
            files = [item["title"] for item in page.get("images", [])]
            if not any("MR2" in filename for filename in files):
                extra = api({"action": "query", "list": "allimages", "aiprefix": monster["name"],
                             "ailimit": 100})
                files += ["File:" + item["name"] for item in extra["query"]["allimages"]]
            monster["candidates"] = files
            expected = []
            for name in (monster["name"], monster["page"]):
                expected += [name + " MR2-0", name + " MR2"]

            def score(filename):
                base = filename[5:].rsplit(".", 1)[0].replace("_", " ").casefold()
                if "card" in base.casefold() or "mr2" not in base.casefold():
                    return -1
                for index, name in enumerate(expected):
                    if base == name.casefold():
                        return 100 - index
                if "mr2-0" in base.casefold():
                    return 20
                return 10

            ranked = sorted(files, key=score, reverse=True)
            if ranked and score(ranked[0]) >= 0:
                monster["file"] = ranked[0]
            else:
                fallback = {"Forward Golem": "File:Forward Golem 2.png",
                            "Scaled Jell": "File:Scaled Jell.png"}
                monster["file"] = fallback.get(monster["name"])
    return monsters


def image_urls(monsters):
    selected = {m["file"] for m in monsters if m["file"]}
    info = {}
    for group in chunks(sorted(selected)):
        data = api({"action": "query", "prop": "imageinfo", "iiprop": "url|size",
                    "titles": "|".join(group)})
        for page in data["query"]["pages"].values():
            if "imageinfo" in page:
                info[page["title"].replace("_", " ")] = page["imageinfo"][0]
    return info


def safe_name(monster):
    name = re.sub(r"[^A-Za-z0-9]+", "_", monster["name"]).strip("_")
    return "%03d_%s.img" % (monster["number"], name)


def download_one(monster, info, folder):
    file_title = monster["file"].replace("_", " ") if monster["file"] else None
    if not file_title or file_title not in info:
        return monster["number"], "missing image info"
    path = os.path.join(folder, "renders", safe_name(monster))
    if not os.path.exists(path):
        url = info[file_title]["url"]
        response = requests.get(url, timeout=45)
        response.raise_for_status()
        image = Image.open(io.BytesIO(response.content))
        image.load()
        with open(path, "wb") as output:
            output.write(response.content)
    with Image.open(path) as image:
        monster["width"], monster["height"] = image.size
    monster["local"] = os.path.join("renders", safe_name(monster))
    return monster["number"], None


def fetch(folder):
    os.makedirs(os.path.join(folder, "renders"), exist_ok=True)
    monsters = find_renders(catalog())
    missing = [m for m in monsters if not m["file"]]
    for monster in missing:
        print("NO MR2 IMAGE", monster["number"], monster["name"], monster["page"], monster["candidates"])
    if missing:
        raise RuntimeError("%d monsters have no MR2 render" % len(missing))
    info = image_urls(monsters)
    errors = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        jobs = [pool.submit(download_one, m, info, folder) for m in monsters]
        for done, job in enumerate(concurrent.futures.as_completed(jobs), 1):
            number, error = job.result()
            if error:
                errors.append((number, error))
            if done % 50 == 0 or done == len(jobs):
                print("Checked %d/%d renders" % (done, len(jobs)), flush=True)
    if errors:
        raise RuntimeError("Download errors: " + repr(errors))
    with open(os.path.join(folder, "catalog.json"), "w", encoding="utf-8") as output:
        json.dump(monsters, output, ensure_ascii=False, indent=2)
    print("Saved all %d renders and the catalog in %s" % (len(monsters), folder))


def font(size, bold=False):
    names = ["DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf",
             "C:/Windows/Fonts/segoeuib.ttf" if bold else "C:/Windows/Fonts/segoeui.ttf"]
    for name in names:
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default(size=size)


def fit_text(draw, text, maximum, initial, bold=False, minimum=20):
    for size in range(initial, minimum - 1, -1):
        face = font(size, bold)
        if draw.textbbox((0, 0), text, font=face)[2] <= maximum:
            return face
    return font(minimum, bold)


def compose(folder, output):
    with open(os.path.join(folder, "catalog.json"), encoding="utf-8") as source:
        monsters = json.load(source)
    cols, cell_w, cell_h = 8, 400, 420
    margin, gap, section_h = 48, 22, 86
    width = margin * 2 + cols * cell_w
    title_h = 190
    sections = []
    for monster in monsters:
        if not sections or sections[-1][0] != monster["section"]:
            sections.append((monster["section"], []))
        sections[-1][1].append(monster)
    height = title_h + margin
    for _, members in sections:
        height += section_h + math.ceil(len(members) / cols) * cell_h + gap
    sheet = Image.new("RGB", (width, height), "#07131d")
    draw = ImageDraw.Draw(sheet)
    draw.rectangle((0, 0, width, title_h), fill="#0c2731")
    draw.text((margin, 30), "MONSTER RANCHER 2", font=font(64, True), fill="#f3d98b")
    draw.text((margin, 110), "Los 408 monstruos y variaciones · Modelos 3D de PlayStation",
              font=font(30), fill="#d7edf0")
    draw.text((width - margin, 118), "391 obtenibles + 17 enemigos",
              font=font(25), fill="#8fc8c8", anchor="ra")
    y = title_h
    special = Image.new("RGB", (cell_w - 16, cell_h - 16), "#102b36")
    for section, members in sections:
        count = len(members)
        draw.rectangle((margin, y + 18, width - margin, y + section_h - 8), fill="#123b43")
        draw.text((margin + 22, y + 28), section.upper(), font=font(34, True), fill="#f3d98b")
        draw.text((width - margin - 22, y + 37), "%d variaciones" % count,
                  font=font(23), fill="#b4d5d5", anchor="ra")
        y += section_h
        for index, monster in enumerate(members):
            col, row = index % cols, index // cols
            x, top = margin + col * cell_w, y + row * cell_h
            card = special.copy()
            card_draw = ImageDraw.Draw(card)
            border = {"enemy": "#b76878", "special": "#b89a52"}.get(monster["kind"], "#28727a")
            card_draw.rounded_rectangle((0, 0, card.width - 1, card.height - 1), radius=16,
                                        outline=border, width=3)
            with Image.open(os.path.join(folder, monster["local"])) as source:
                image = source.convert("RGB")
            image.thumbnail((card.width - 18, 278), Image.Resampling.LANCZOS)
            ix = (card.width - image.width) // 2
            iy = 8 + (278 - image.height) // 2
            card.paste(image, (ix, iy))
            number_color = {"enemy": "#f3a1ad", "special": "#f3d98b"}.get(monster["kind"], "#7fd5d7")
            card_draw.text((14, 292), "%03d" % monster["number"], font=font(24, True), fill=number_color)
            name_face = fit_text(card_draw, monster["name"], card.width - 28, 29, True, 21)
            card_draw.text((card.width // 2, 325), monster["name"], font=name_face,
                           fill="#f5f5ef", anchor="ma")
            breed = "%s / %s" % (monster["species"], monster["sub"])
            breed_face = fit_text(card_draw, breed, card.width - 28, 22, False, 18)
            card_draw.text((card.width // 2, 363), breed, font=breed_face,
                           fill="#a9c9cd", anchor="ma")
            sheet.paste(card, (x + 8, top + 2))
        y += math.ceil(count / cols) * cell_h + gap
    draw.text((width - margin, height - 28), "Numeración y razas: Monster Rancher 2 Encyclopedia · Renders: Monster Rancher Wiki",
              font=font(17), fill="#739399", anchor="rs")
    sheet.save(output, optimize=True)
    print("Saved %s (%dx%d, %d monsters)" % (output, width, height, len(monsters)))


if __name__ == "__main__":
    if len(sys.argv) < 4 or sys.argv[1] not in ("fetch", "compose"):
        sys.exit("usage: mr2_monster_sheet.py fetch <work-dir> <ignored> | compose <work-dir> <out.png>")
    if sys.argv[1] == "fetch":
        fetch(sys.argv[2])
    else:
        compose(sys.argv[2], sys.argv[3])
