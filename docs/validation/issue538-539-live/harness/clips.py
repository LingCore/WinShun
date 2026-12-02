# The clips of a (stopped) Win顺 profile's clipboard history, as JSON:
#   python -I clips.py <clipboard.db> <out.json>
import json
import sqlite3
import sys

db, out = sys.argv[1], sys.argv[2]
con = sqlite3.connect(db)
rows = [
    dict(id=r[0], kind=r[1], text=r[2], width=r[3], height=r[4], bytes=r[5], created=r[6])
    for r in con.execute("select id, kind, text, width, height, bytes, created from clips order by id")
]
con.close()
with open(out, "w", encoding="utf-8") as f:
    json.dump(rows, f, ensure_ascii=False)
