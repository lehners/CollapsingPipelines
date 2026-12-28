#!/usr/bin/env python3
"""check-counts.py <output> <query-dir> <tsv>

Compares the result counts in a run's output (`queryname: <q>`, then the count as the first line that is only a number)
against each query's `-- Result size` in <query-dir>/*.sql, for drivers that do not check them themselves (DuckDB).
Writes <tsv>: query, count, expected, ok|MISMATCH|no-result|no-expected; prints one summary line; exit 1 if any query
with a result is not ok. Queries that did not finish (timeout, kill) have no result and are listed as no-result.
"""
import os
import sys


def parse_expected(query_dir):
    """queryname -> the first `-- Result size: N` after its `\\set queryname`. A commented-out query (`--\\set
    queryname`) ends the previous one: its size line must not be taken for it (dblp_acyclic_216_03 / 216_04)."""
    expected, current = {}, None
    for name in sorted(os.listdir(query_dir)):
        if name.endswith(".sql"):
            for line in open(os.path.join(query_dir, name)):
                s = line.strip()
                if s.startswith("\\set queryname "):
                    current = s.split()[2]
                elif s.startswith("--\\set queryname "):
                    current = None
                elif s.startswith("-- Result size:") and current is not None:
                    expected[current] = int(s.split(":")[1])
                    current = None
    return expected


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    output, query_dir, tsv = sys.argv[1:]
    expected = parse_expected(query_dir)
    counts, order, q = {}, [], None
    for line in open(output):
        if line.startswith("queryname: "):
            q = line.split()[1]
            order.append(q)
        elif q is not None and q not in counts and line.strip().isdigit():
            counts[q] = int(line.strip())
    bad = 0
    with open(tsv, "w") as out:
        out.write("query\tcount\texpected\tstatus\n")
        for q in dict.fromkeys(order):
            got, exp = counts.get(q), expected.get(q)
            status = "no-result" if got is None else "no-expected" if exp is None else "ok" if got == exp else "MISMATCH"
            bad += status not in ("ok", "no-result")
            out.write(f"{q}\t{'' if got is None else got}\t{'' if exp is None else exp}\t{status}\n")
    n = len(dict.fromkeys(order))
    print(f"counts {output}: {n} queries, {sum(1 for q in counts if expected.get(q) == counts[q])} ok, {bad} not ok")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
