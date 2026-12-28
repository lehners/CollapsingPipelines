"""The data files of the paper's figures (CSV).

  cells_<panel>_<system>.csv, cellsmem_<panel>_<system>.csv   the microbenchmark figure: x = d (tuples per key), y =
      count(*) time [ms] / memory [GiB]. Panels: (a) J TI (B TI S) = spec L<d>-tr<d>k, (b) (B TI S) TI J = L<d>-ti<d>k,
      (c) J BI (B TI S) = L<d>-bi<d>k, (d) B BI S = P<d> (TI top-insert, BI bottom-insert; every relation R(k, v) has
      d tuples per key, all joins on the shared key, |S| = 4,032,000). The paper shows (a), (b),
      and (d), the latter as its row (c).
  spd<B>_<time|mem>_TC_<family>.csv   the headline figure: per CE query of the family, x = expansion (result size /
      input rows, clamped at 10^-4), y = baseline / Telescoping + Collapsing (speedup, memory reduction); baseline B
      is Eager (E) or Flat (F).
"""
import collections
import os
import re

from queries import expected_sizes, input_rows
from rundata import GiB

FAMILIES = ["dblp", "epinions", "hetio", "job", "watdiv", "yago"]
PANELS = {"a": re.compile(r"L(\d+)-tr\d+k"), "b": re.compile(r"L(\d+)-ti\d+k"), "c": re.compile(r"L(\d+)-bi\d+k"),
          "d": re.compile(r"P(\d+)")}


def micro_cells(run):
    """{panel: (time, memory)} with time[system][d] in ms and memory[system][d] in GiB, from the chainsUniform
    count(*) microbenchmark. Every system must have every d Flat has."""
    rows = [r for r in run.micro if (r["shape"], r["consumer"]) == ("chainsUniform", "count")]
    systems = sorted({r["system"] for r in rows}, key=list(dict.fromkeys(r["system"] for r in rows)).index)
    cells = {}
    for p, rx in PANELS.items():
        tm, mm = collections.defaultdict(dict), collections.defaultdict(dict)
        for r in rows:
            if (m := rx.fullmatch(r["spec"])):
                tm[r["system"]][int(m.group(1))] = 1000 * r["time"]
                mm[r["system"]][int(m.group(1))] = r["mem"] / GiB
        for s in systems:
            if sorted(tm[s]) != sorted(tm["F"]):
                raise SystemExit(f"micro panel {p}: {s} has d = {sorted(tm[s])}, Flat {sorted(tm['F'])}")
        cells[p] = (tm, mm)
    return cells


def write_micro(cells, out):
    for p, (tm, mm) in cells.items():
        for s in tm:
            xs = sorted(tm["F"])
            _write(out, f"cells_{p}_{s}.csv", [f"{x},{tm[s][x]:.6g}" for x in xs])
            _write(out, f"cellsmem_{p}_{s}.csv", [f"{x},{mm[s][x]:.6g}" for x in xs])


def write_headline(run, out):
    """Per family and baseline (Eager, Flat): expansion vs. baseline / TC, for time and memory."""
    ir, ex = input_rows(), expected_sizes()
    for what, data in (("time", run.time), ("mem", run.mem)):
        tc = data[("count", "TC")]
        for base in ("E", "F"):
            b = data[("count", base)]
            assert sorted(b) == sorted(tc)
            by_family = {f: [] for f in FAMILIES}
            for q in sorted(b):
                by_family[q.split("_")[0]].append(f"{max(ex[q] / ir[q], 1e-4):.6g},{b[q] / tc[q]:.6g}")
            for f, lines in by_family.items():
                _write(out, f"spd{base}_{what}_TC_{f}.csv", lines)


def _write(out, name, lines):
    with open(os.path.join(out, name), "w") as fh:
        fh.writelines(line + "\n" for line in lines)
