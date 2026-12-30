#!/usr/bin/env python3
"""Génère src/titles_db.c/h depuis les bases PS4/PS5 de sharpemu-site.

Sources par défaut :
  https://raw.githubusercontent.com/sharpemu/sharpemu-site/main/src/data/games.json
  https://raw.githubusercontent.com/sharpemu/sharpemu-site/main/src/data/ps4-games.json

Usage :
  python3 tools/update_titles_db.py
  python3 tools/update_titles_db.py --ps5 games.json --ps4 ps4-games.json
"""

from __future__ import annotations

import argparse
import json
import urllib.request
from pathlib import Path

URL_PS5 = "https://raw.githubusercontent.com/sharpemu/sharpemu-site/main/src/data/games.json"
URL_PS4 = "https://raw.githubusercontent.com/sharpemu/sharpemu-site/main/src/data/ps4-games.json"
ROOT = Path(__file__).resolve().parent.parent


def load_json(url_or_path: str):
    if url_or_path.startswith("http://") or url_or_path.startswith("https://"):
        with urllib.request.urlopen(url_or_path, timeout=60) as r:
            return json.loads(r.read().decode("utf-8"))
    return json.loads(Path(url_or_path).read_text(encoding="utf-8"))


def clean_name(name: object) -> str:
    if not isinstance(name, str):
        return ""
    out = " ".join(name.replace("\t", " ").replace("\r", " ").replace("\n", " ").split())
    return out[:120]


def c_escape(s: str) -> str:
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "?":
            out.append("\\?")
        elif ch == "\t":
            out.append("\\t")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif 32 <= ord(ch) < 127 or ord(ch) >= 160:
            out.append(ch)
        else:
            out.append(" ")
    return "".join(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ps5", default=URL_PS5)
    ap.add_argument("--ps4", default=URL_PS4)
    args = ap.parse_args()
    mapping: dict[str, tuple[int, str]] = {}
    for source, prio in ((args.ps4, 1), (args.ps5, 2)):
        for item in load_json(source):
            if not isinstance(item, dict):
                continue
            name = clean_name(item.get("name"))
            if not name:
                continue
            ids = set(item.get("allTitleIds") or [])
            if item.get("titleId"):
                ids.add(item["titleId"])
            for raw in ids:
                tid = str(raw).split("_")[0].upper()
                if len(tid) != 9 or tid[:4] not in ("PPSA", "CUSA") or not tid[4:].isalnum():
                    continue
                if tid not in mapping or prio >= mapping[tid][0]:
                    mapping[tid] = (prio, name)
    entries = sorted((tid, name) for tid, (_p, name) in mapping.items())
    header = """/* Généré par tools/update_titles_db.py — ne pas éditer à la main. */
#ifndef PS5SYNC_TITLES_DB_H
#define PS5SYNC_TITLES_DB_H
#include <stddef.h>

/* Retourne 0 et copie le nom du jeu dans out si le title id est connu. */
int titles_db_lookup(const char *title_id, char *out, size_t outsz);

#endif
"""
    (ROOT / "src" / "titles_db.h").write_text(header, encoding="utf-8")

    chunk: list[str] = []
    total = 0
    for tid, name in entries:
        rec = f"{tid}\t{name}\n"
        esc = c_escape(rec)
        # byte length in UTF-8, matching the C literal contents
        total += len(rec.encode("utf-8"))
        chunk.append(f'"{esc}"')
    data_lines: list[str] = []
    line = ""
    for item in chunk:
        if len(line) + len(item) + 1 > 1000:
            data_lines.append("    " + line)
            line = ""
        line += item
    if line:
        data_lines.append("    " + line)
    offsets = []
    off = 0
    for tid, name in entries:
        offsets.append(off)
        off += len(f"{tid}\t{name}\n".encode("utf-8"))
    off_lines = []
    for i in range(0, len(offsets), 16):
        off_lines.append("    " + ", ".join(str(x) for x in offsets[i : i + 16]) + ",")
    c = """/* Généré par tools/update_titles_db.py — ne pas éditer à la main. */
#include "titles_db.h"
#include <string.h>
#include <ctype.h>

static const char kTitlesData[] =
""" + "\n".join(data_lines) + """;

static const unsigned int kTitlesOffsets[] = {
""" + "\n".join(off_lines) + """
};
static const int kTitlesCount = (int)(sizeof(kTitlesOffsets) / sizeof(kTitlesOffsets[0]));

int titles_db_lookup(const char *title_id, char *out, size_t outsz) {
    if (!title_id || !out || outsz == 0) return -1;
    out[0] = 0;
    char key[16];
    size_t n = strlen(title_id);
    if (n > 12) n = 12;
    for (size_t i = 0; i < n; i++) key[i] = (char)toupper((unsigned char)title_id[i]);
    key[n] = 0;
    if (n > 9 && key[9] == '_') key[9] = 0;
    if (strlen(key) != 9) return -1;
    int lo = 0, hi = kTitlesCount - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const char *rec = kTitlesData + kTitlesOffsets[mid];
        int cmp = memcmp(rec, key, 9);
        if (cmp == 0) {
            if (rec[9] != '\\t') return -1;
            const char *start = rec + 10;
            const char *end = strchr(start, '\\n');
            size_t len = end ? (size_t)(end - start) : strlen(start);
            if (len >= outsz) len = outsz - 1;
            memcpy(out, start, len);
            out[len] = 0;
            return out[0] ? 0 : -1;
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}
"""
    (ROOT / "src" / "titles_db.c").write_text(c, encoding="utf-8")
    print(f"titles_db: {len(entries)} entrées, {total} octets de données")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
