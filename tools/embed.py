#!/usr/bin/env python3
"""Embed www/index.html as a C byte array (robuste UTF-8 / grosses pages)."""
import sys
from pathlib import Path

src = Path(sys.argv[1])
dst = Path(sys.argv[2])
data = src.read_bytes()
lines = ["/* Genere par tools/embed.py depuis www/index.html — ne pas editer */",
         "#ifndef PS5SYNC_DASHBOARD_EMBED_H",
         "#define PS5SYNC_DASHBOARD_EMBED_H",
         f"static const unsigned char DASHBOARD_HTML[] = {{"]
row = []
for i, b in enumerate(data):
    row.append(f"0x{b:02x}")
    if len(row) == 20:
        lines.append(",".join(row) + ",")
        row = []
row.append("0x00")
lines.append(",".join(row))
lines.append("};")
lines.append("#endif")
dst.parent.mkdir(parents=True, exist_ok=True)
dst.write_text("\n".join(lines) + "\n", encoding="utf-8")
print(f"dashboard: {len(data)} octets -> {dst}")
