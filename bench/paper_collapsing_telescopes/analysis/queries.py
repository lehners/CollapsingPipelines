"""Facts about the benchmark queries themselves, independent of any run: the ground-truth result size, the base
tables, and from those the query's *expansion* = result size / input rows, which splits the CE corpus into shrinking
(expansion < 1) and expanding (expansion >= 1) queries.

Sources: the query files (bench/ce/queries/*.sql, bench/ssb/sf10/q*.sql) and inputs/table_rows.tsv, the exact row
count of every base table, taken from the cardinality cache factDB/gen/estimates.db (table `Estimates`, the entries
`SELECT count(*) FROM <t> <alias> WHERE 1=1;`).
"""
import csv
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
CE_QUERIES = os.path.join(REPO, "bench", "ce", "queries", "*.sql")
SSB_QUERIES = os.path.join(REPO, "bench", "ssb", "sf10", "q*.sql")
TABLE_ROWS = os.path.join(HERE, "inputs", "table_rows.tsv")

# A query file holds many queries, each started by `\set queryname <name>`. A commented-out `--\set queryname` starts
# an inactive query: lines up to the next start belong to it and must not be attributed to the previous query.
RE_START = re.compile(r"(--)?\s*\\set queryname (\S+)")


def _active_lines(path):
    """(query, line) for every line of an active query in one query file."""
    q = None
    for line in open(path):
        m = RE_START.match(line)
        if m:
            q = None if m.group(1) else m.group(2)
        elif q:
            yield q, line


def expected_sizes():
    """{query: result size} from the `-- Result size: N` line of every active CE and SSB SF10 query: the ground truth
    every system's count is checked against."""
    exp = {}
    for path in glob.glob(CE_QUERIES) + glob.glob(SSB_QUERIES):
        for q, line in _active_lines(path):
            m = re.match(r"--\s*Result size:\s*(\d+)", line)
            if m:
                if q in exp and exp[q] != int(m.group(1)):
                    sys.exit(f"two result sizes for {q}")
                exp[q] = int(m.group(1))
    return exp


def query_tables():
    """{query: base tables, a table used twice listed twice} for every active CE query, from `from t1 a, t2 b ... where`."""
    out, sql = {}, {}
    for path in glob.glob(CE_QUERIES):
        for q, line in _active_lines(path):
            if line.lower().startswith("select"):
                if q in out:
                    sys.exit(f"{q} twice")
                sql[q] = ""
            if q in sql and q not in out:
                sql[q] += line
                if ";" in line:
                    m = re.search(r"\bfrom\s+(.*?)\s+where\b", sql[q], re.I | re.S)
                    if not m:
                        sys.exit(f"{q}: no from ... where")
                    out[q] = [t.strip().split()[0] for t in m.group(1).split(",")]
    return out


def input_rows():
    """{query: input rows} = the sum of its base tables' row counts (a table used twice counts twice). CE only."""
    rows = {r["table"]: int(r["rows"]) for r in csv.DictReader(open(TABLE_ROWS), delimiter="\t")}
    return {q: sum(rows[t] for t in ts) for q, ts in query_tables().items()}


def split_by_expansion(queries):
    """(shrinking, expanding): the CE queries whose result is smaller than the sum of their input rows, and the rest."""
    ir, ex = input_rows(), expected_sizes()
    return [q for q in queries if ex[q] / ir[q] < 1], [q for q in queries if ex[q] / ir[q] >= 1]


def expansion(q, ir, ex):
    """Result size / input rows of one CE query."""
    return ex[q] / ir[q]
