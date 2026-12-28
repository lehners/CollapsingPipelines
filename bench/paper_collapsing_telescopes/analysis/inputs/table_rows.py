"""Writes table_rows.tsv: the exact row count of every CE base table, from the cardinality cache factDB/gen/estimates.db
(table Estimates, the entries `SELECT count(*) FROM <t> <alias> WHERE 1=1;`). Independent of any run. The SSB tables
are left out: the cache holds them for whichever scale factor ran last, and only CE queries are split by input rows.

    python3 bench/paper_collapsing_telescopes/analysis/inputs/table_rows.py [estimates.db]
"""
import os, re, sqlite3, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), *[os.pardir] * 4))
db = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "factDB", "gen", "estimates.db")
SSB = {"customer", "date", "lineorder", "part", "supplier"}
con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
rows = {}
for sql, est in con.execute("select queryID, estimate from Estimates where queryID like '% WHERE 1=1;'"):
    m = re.match(r"SELECT count\(\*\) FROM (\w+) \w+ WHERE 1=1;", sql)
    if m and m.group(1) not in SSB:
        rows[m.group(1)] = est
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "table_rows.tsv"), "w") as out:
    out.write("table\trows\n")
    for t, n in sorted(rows.items()):
        out.write(f"{t}\t{n}\n")
