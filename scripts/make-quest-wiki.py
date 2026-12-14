"""Builds QuestWikiData.h: every quest's Guild Wars Wiki page and the route maps on it.

Reads the quest pages linked from the wiki's quest lists (Prophecies, Factions, Nightfall, Eye of the
North, Beyond, Core, and the "missions and primary quests" lists) through the MediaWiki API and keeps
from each page's {{Quest infobox}}: id (the game's quest id, where the wiki has it), name, and the
map pictures (map = [[File:...]], map2 = ...).

  python -I scripts/make-quest-wiki.py --fetch   # read the wiki, write scripts/data/quests/quests.tsv
  python -I scripts/make-quest-wiki.py           # only regenerate the header from the TSV

The TSV: id<TAB>page title<TAB>quest name<TAB>maps ('|'-separated file names).
"""
import json
import re
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TSV = ROOT / "scripts" / "data" / "quests" / "quests.tsv"
OUT = ROOT / "src" / "core" / "src" / "modules" / "QuestWikiData.h"

LISTS = [
    "List of Prophecies missions and primary quests",
    "List of Factions missions and primary quests",
    "List of Nightfall missions and primary quests",
    "List of Eye of the North missions and primary quests",
    "List of Prophecies quests",
    "List of Factions quests",
    "List of Nightfall quests",
    "List of Eye of the North quests",
    "List of Beyond quests",
    "List of Core quests",
]

API = "https://wiki.guildwars.com/api.php"
AGENT = "GWR-Tools-data-script/1.0"


def api(params):
    url = API + "?" + urllib.parse.urlencode({"action": "query", "format": "json", **params})
    req = urllib.request.Request(url, headers={"User-Agent": AGENT})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.load(r)


def clean(s):
    return re.sub(r"[‎‏]", "", s).strip()


def infobox(content):
    start = re.search(r"\{\{\s*Quest infobox", content, re.I)
    if not start:
        return None
    box = content[start.start():]
    end = re.search(r"\n\s*\}\}", box)
    if end:
        box = box[: end.start()]
    fields = {}
    for m in re.finditer(r"^\s*\|\s*([\w ]+?)\s*=\s*(.*)$", box, re.M):
        fields[m.group(1).lower()] = m.group(2).strip()
    maps = []
    for key in sorted(k for k in fields if re.fullmatch(r"map\d*", k)):
        for f in re.finditer(r"\[\[\s*(?:File|Image)\s*:\s*([^|\]]+)", fields[key], re.I):
            name = clean(f.group(1)).replace("_", " ")
            if name and name not in maps:
                maps.append(name)
    return fields, maps


def fetch():
    rows = {}
    for title in LISTS:
        cont = {}
        while True:
            r = api({"generator": "links", "titles": title, "gplnamespace": 0, "gpllimit": 50, "prop": "revisions",
                     "rvprop": "content", "rvslots": "main", "redirects": 1, **cont})
            for page in r.get("query", {}).get("pages", {}).values():
                revs = page.get("revisions")
                if not revs:
                    continue
                parsed = infobox(revs[0]["slots"]["main"]["*"])
                if not parsed:
                    continue
                fields, maps = parsed
                maps = [m.replace("{{PAGENAME}}", page["title"]) for m in maps]
                qid = re.sub(r"\D", "", fields.get("id", ""))
                name = clean(re.sub(r"\[\[|\]\]", "", fields.get("name", ""))) or re.sub(r" \([^)]*\)$", "", page["title"])
                rows[page["title"]] = (qid, page["title"], name, "|".join(maps))
            if "continue" not in r:
                break
            cont = r["continue"]
            time.sleep(0.5)
        print(f"{title}: {len(rows)} quests so far", file=sys.stderr)
    # Drop pictures the wiki does not have (broken links on the quest pages).
    files = sorted({m for r in rows.values() for m in r[3].split("|") if m})
    missing = set()
    for i in range(0, len(files), 50):
        r = api({"prop": "imageinfo", "iiprop": "size", "titles": "|".join("File:" + f for f in files[i:i + 50])})
        norm = {n["to"]: n["from"] for n in r["query"].get("normalized", [])}
        for page in r["query"]["pages"].values():
            if not page.get("imageinfo"):
                missing.add(norm.get(page["title"], page["title"]).removeprefix("File:"))
    print(f"{len(missing)} map pictures missing on the wiki: {sorted(missing)}", file=sys.stderr)
    for key, (qid, title, name, maps) in rows.items():
        rows[key] = (qid, title, name, "|".join(m for m in maps.split("|") if m and m not in missing))
    TSV.parent.mkdir(parents=True, exist_ok=True)
    with TSV.open("w", encoding="utf-8", newline="\n") as f:
        for row in sorted(rows.values(), key=lambda r: r[1]):
            f.write("\t".join(row) + "\n")


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate():
    rows = [line.rstrip("\n").split("\t") for line in TSV.read_text(encoding="utf-8").splitlines() if line.strip()]
    lines = [
        "// Generated by scripts/make-quest-wiki.py from the Guild Wars Wiki quest lists and the quest pages'",
        "// {{Quest infobox}} (wiki.guildwars.com). Do not edit by hand.",
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace gwr::quest_wiki_data {",
        "",
        "// id: the game's quest id, 0 where the wiki has none. name: the English quest name. page: the wiki",
        "// page title. maps: route pictures on that page ('|'-separated wiki file names), may be empty.",
        "struct QuestPage {",
        "    uint32_t id;",
        "    const char* name;",
        "    const char* page;",
        "    const char* maps;",
        "};",
        "",
        "inline constexpr QuestPage kQuestPages[] = {",
    ]
    for qid, title, name, maps in rows:
        lines.append(f"    {{{int(qid) if qid else 0}, {cstr(name)}, {cstr(title)}, {cstr(maps)}}},")
    lines += ["};", "", "}", ""]
    OUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"{OUT.name}: {len(rows)} quests, {sum(1 for r in rows if r[0])} with id, {sum(1 for r in rows if r[3])} with a map",
          file=sys.stderr)


if __name__ == "__main__":
    if "--fetch" in sys.argv or not TSV.exists():
        fetch()
    generate()
