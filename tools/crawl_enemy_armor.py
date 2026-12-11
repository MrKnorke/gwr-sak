"""Builds data/enemy_armor.csv from the Guild Wars Wiki (MediaWiki API, wikitext).

One row per {{NPC statistics}} block of every page in the "NPCs by type" categories (and pages that
have an NPC infobox type but no statistics). Run:  python tools/crawl_enemy_armor.py
Polite on purpose: one request at a time, a pause between requests, a descriptive User-Agent.
"""
import csv, json, re, sys, time, urllib.parse, urllib.request
from pathlib import Path

API = "https://wiki.guildwars.com/api.php"
UA = "GWR-Tools-datacrawler (personal hobby project; one request at a time)"
PAUSE = 1.0
OUT = Path(__file__).resolve().parent.parent / "data" / "enemy_armor.csv"
FIELDS = ["blunt", "piercing", "slashing", "cold", "earth", "fire", "lightning", "dark", "holy"]


def call(**params):
    url = API + "?" + urllib.parse.urlencode({**params, "format": "json"})
    for attempt in range(5):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=60) as r:
                data = json.load(r)
            time.sleep(PAUSE)
            return data
        except Exception as e:  # noqa: BLE001
            print("retry", attempt, e, file=sys.stderr)
            time.sleep(5 * (attempt + 1))
    raise SystemExit("giving up on " + url)


def members(category, kind):
    out, cont = [], {}
    while True:
        d = call(action="query", list="categorymembers", cmtitle=category, cmlimit=500, cmtype=kind, **cont)
        out += [m["title"] for m in d["query"]["categorymembers"]]
        if "continue" not in d:
            return out
        cont = d["continue"]


def collect_pages():
    seen_cats, pages = set(), set()
    todo = members("Category:NPCs by type", "subcat")
    while todo:
        cat = todo.pop()
        if cat in seen_cats:
            continue
        seen_cats.add(cat)
        pages.update(members(cat, "page"))
        todo += members(cat, "subcat")
        print(f"{len(seen_cats)} categories, {len(pages)} pages", file=sys.stderr)
    return sorted(pages)


def fetch_wikitext(titles):
    d = call(action="query", prop="revisions", rvprop="content", rvslots="main", titles="|".join(titles), redirects=1)
    out = {}
    for p in d["query"]["pages"].values():
        revs = p.get("revisions")
        if revs:
            out[p["title"]] = revs[0]["slots"]["main"]["*"]
    return out


def field(block, name):
    m = re.search(r"\|\s*" + name + r"\s*=\s*([^\n|]*)", block)
    return m.group(1).strip() if m else ""


def num(v):
    m = re.search(r"-?\d+", v)
    return m.group(0) if m else ""


def rows_for(title, text):
    info = re.search(r"\{\{NPC infobox(.*?)\n\}\}", text, re.S)
    ctype = field(info.group(1), "type") if info else ""
    ctype = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]*)\]\]", r"\1", ctype)
    prof = field(info.group(1), "profession") if info else ""
    stats = re.findall(r"\{\{NPC statistics(.*?)\n\}\}", text, re.S)
    rows = []
    for i, s in enumerate(stats):
        vals = [num(field(s, f)) for f in FIELDS]
        if any(vals):
            rows.append([title, ctype, prof, field(s, "level"), i] + vals)
    if not rows and ctype:
        rows.append([title, ctype, prof, "", 0] + [""] * len(FIELDS))
    return rows


def main():
    pages = collect_pages()
    print(len(pages), "pages", file=sys.stderr)
    rows = []
    for i in range(0, len(pages), 50):
        for title, text in fetch_wikitext(pages[i:i + 50]).items():
            rows += rows_for(title, text)
        print(f"{min(i + 50, len(pages))}/{len(pages)} pages read, {len(rows)} rows", file=sys.stderr)
    rows.sort(key=lambda r: (r[0].lower(), r[4]))
    OUT.parent.mkdir(parents=True, exist_ok=True)
    with open(OUT, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["name", "type", "profession", "level", "variant"] + FIELDS)
        w.writerows(rows)
    print("wrote", OUT, len(rows), "rows", file=sys.stderr)


if __name__ == "__main__":
    main()
