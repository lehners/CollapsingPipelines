"""Reads one paper run (the directory run/paper-run.sh writes) and checks it.

A run directory holds, per phase (count, output, nocache, ssb, ...):
  <phase>/timing/<system>.txt          benchAll / driver output: per query `queryname: q`, the count, the
                                       `[s] execution: (...)` line with min/max/median over the timed runs, the per-part
                                       medians `--N(...)`, under -o a `checksum` line; a failed query has a
                                       `paper-run: q exit <code>` line (124 timeout, 134 wrong count, 137 out of memory)
  <phase>/timing/<system>.check.tsv    competitors only: the counts of a separate, untimed pass
  <phase>/memory/<system>/summary_*.tsv  peak RSS and RSS at start per query, one process per query
  micro/<shape>-<consumer>/summary.tsv the microbenchmark (bench/scripts/chains.sh)
  sya/timings_revision.csv, run_ce.log Shredded Yannakakis (phase sya): its runner's per-repetition times
                                       (`duration(µs),method,variant,query`, methods Yannakakis and BinaryJoin) and its
                                       output, which prints each plan's count(*) per repetition
  summary.tsv, meta-<phase>.json       the kit's own per-system counts, and the binaries and flags of each phase
Systems are named by the kit's tags (F, E, IV, T, TC, EC, ...), never by flag strings: a flag string changed meaning on
2026-11-27 (Collapsing `k`, unchained table `u`), the tags did not. SSB systems carry the prefix `ssb_sf10-`, which is
dropped here (the phase `ssb` already says it).
"""
import csv
import glob
import json
import os
import re
import statistics

from queries import expected_sizes

GiB = 2 ** 30
UMBRA = "umbra_le"          # every Umbra configuration's tag starts with this
COMPETITORS = ("duckdb",)   # plus every Umbra configuration: no per-part times

RE_EXEC = re.compile(r"\[s\] execution: \((?:(\d+) warmups, (\d+) runs, )?([\d.]+) min, ([\d.]+) max, ([\d.]+) median, "
                     r"([\d.]+)% relMAD, ([\d.]+) avg")
RE_PART = re.compile(r"^\s+--(\d+)\([\d.]+ min, [\d.]+ max, ([\d.]+) median")
RE_FAIL = re.compile(r"^paper-run: (\S+) exit (\S+)")
RE_REPS = re.compile(r"^# warmups (\d+) runs (\d+)")     # first line of an Umbra result file


def is_competitor(system):
    return system in COMPETITORS or system.startswith(UMBRA)


# --- parsing ---------------------------------------------------------------------------------------------------------

def parse_timing(path):
    """{query: {counts, exec, parts, fail, checksums}} for one result file. `exec` is None if the query never finished;
    `fail` the exit code of a failed query."""
    res, q, reps = {}, None, None
    new = lambda: {"counts": set(), "exec": None, "parts": [], "fail": None, "checksums": set()}
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        if (m := RE_REPS.match(line)):
            reps = m.groups()
        elif line.startswith("queryname: "):
            q = line.split()[1]
            res.setdefault(q, new())
        elif (m := RE_FAIL.match(line)):
            res.setdefault(m.group(1), new())["fail"] = m.group(2)
        elif q is None:
            continue
        elif re.fullmatch(r"\d+", line.strip()):
            res[q]["counts"].add(int(line.strip()))
        elif line.startswith("checksum "):
            res[q]["checksums"].add(line.split()[1])
        elif (m := RE_EXEC.search(line)):
            if res[q]["exec"] is not None:
                raise SystemExit(f"{path}: two execution lines for {q}")
            w, r, mn, mx, med, rel, avg = m.groups()
            # Umbra's execution line has no repetition counts; its file states them once in the first line
            if w is None and reps:
                w, r = reps
            res[q]["exec"] = dict(warmups=w, runs=r, min=float(mn), max=float(mx), median=float(med),
                                  relmad=float(rel), avg=float(avg))
        elif (m := RE_PART.match(line)) and res[q]["exec"] is not None:
            res[q]["parts"].append(float(m.group(2)))
        elif line.startswith("exit: ") and line != "exit: 0":
            res[q]["fail"] = line.split()[1]
    return res


def _checked_counts(path):
    """{query: count} from a competitor's separate count pass (<system>.check.tsv next to the result file)."""
    check = path[:-4] + ".check.tsv"
    if not os.path.exists(check):
        return {}
    out = {}
    for r in csv.DictReader(open(check), delimiter="\t"):
        c = r.get("umbra", r.get("count", ""))
        if c.isdigit():
            out[r["query"]] = int(c)
    return out


def _system(path):
    return os.path.basename(path)[:-4].removeprefix("ssb_sf10-")


def timing_rows(run, exp):
    """One row per (phase, system, query) with status ok (count == `-- Result size`), wrong_count, no_count (nothing
    printed) or failed (no execution line)."""
    rows = []
    for path in sorted(glob.glob(os.path.join(run, "*", "timing", "*.txt"))):
        if "." in os.path.basename(path)[:-4]:      # per-family part files: the same queries as <system>.txt
            continue
        phase, system = path.split(os.sep)[-3], _system(path)
        checked = _checked_counts(path) if is_competitor(system) else {}
        for q, d in sorted(parse_timing(path).items()):
            e, counts = d["exec"], d["counts"] or ({checked[q]} if q in checked else set())
            status = ("failed" if d["fail"] is not None or e is None else "no_count" if not counts
                      else "ok" if counts == {exp.get(q)} else "wrong_count")
            rows.append(dict(phase=phase, system=system, query=q, status=status, counts=counts,
                             median=e["median"] if e else None, warmups=e["warmups"] if e else None,
                             runs=e["runs"] if e else None, parts=d["parts"], checksums=d["checksums"]))
    return rows


def memory_rows(run):
    """One row per (phase, system, query): exit code and mem = peak RSS - RSS at query start (bytes)."""
    rows = []
    for path in sorted(glob.glob(os.path.join(run, "*", "memory", "*", "summary_*.tsv"))):
        phase, system = path.split(os.sep)[-4], os.path.basename(os.path.dirname(path)).removeprefix("ssb_sf10-")
        for r in csv.DictReader(open(path), delimiter="\t"):
            ok = r["exit"] == "0" and r["peak"] and r["rss_start"]
            rows.append(dict(phase=phase, system=system, query=r["query"], exit=r["exit"],
                             mem=int(r["peak"]) - int(r["rss_start"]) if ok else None))
    return rows


# chains.sh mode -> system tag (`k` = Collapsing, `u` = unchained table)
MICRO_MODES = {"flat": "F", "none": "E", "htv": "IV", "lazy": "T", "nonek": "EC", "htvk": "IVC", "lazyk": "TC",
               "flatu": "Fu", "noneu": "Eu", "htvu": "IVu", "lazyu": "Tu"}


def micro_rows(run):
    """One row per microbenchmark configuration and system: time = median of the timed runs [s], mem = peak RSS - RSS
    at start [bytes]."""
    rows = []
    for path in sorted(glob.glob(os.path.join(run, "micro", "*", "summary.tsv"))):
        shape, consumer = os.path.basename(os.path.dirname(path)).rsplit("-", 1)
        summary = list(csv.DictReader(open(path), delimiter="\t"))
        if not any(r["mode"].endswith("k") for r in summary):
            raise SystemExit(f"{path}: no Collapsing (`k`) mode: written before 2026-11-27, other mode names")
        for r in summary:
            ok = r["time_exit"] == "0" and r["mem_exit"] == "0"
            rows.append(dict(shape=shape, consumer=consumer, spec=r["spec"], system=MICRO_MODES[r["mode"]],
                             time_exit=r["time_exit"], mem_exit=r["mem_exit"], time=float(r["time_s"]),
                             mem=int(float(r["peak_bytes"])) - int(float(r["rss_start_bytes"])) if ok else None,
                             fingerprint=r["data_fingerprint"]))
    return rows


def part_peaks(run, system, query):
    """{part: peak RSS [bytes] after that part} of one query in the count(*) memory pass (`--peak N(...)` lines)."""
    path, = glob.glob(os.path.join(run, "count", "memory", system, "memory_*.txt"))
    peaks, inside = {}, False
    for line in open(path, errors="replace"):
        if line.startswith("queryname: "):
            if inside:
                break
            inside = line.split()[1] == query
        elif inside and (m := re.match(r"\s+--peak (\d+)\((\d+) min", line)):
            peaks[int(m.group(1))] = int(m.group(2))
    if not peaks:
        raise SystemExit(f"{query}: no --peak lines for {system} in {path}")
    return peaks


def host(run):
    """The machine the run's count phase ran on."""
    return json.load(open(os.path.join(run, "meta-count.json")))["host"]


def sya_rows(run):
    """Shredded Yannakakis (phase sya), or None if the run has none: ({method: {query: median [s]}}, {query: set of
    counts}, the runner's query names that are not ours, {(method, query): repetitions}). Its query names are
    lower-case; they are mapped to ours."""
    times_path = os.path.join(run, "sya", "timings_revision.csv")
    if not os.path.exists(times_path):
        return None
    ours = {q.lower(): q for q in expected_sizes()}
    reps, unknown = {}, set()
    for r in csv.DictReader(open(times_path, encoding="utf-8")):
        q = ours.get(r["query"].lower())
        if q is None:
            unknown.add(r["query"])
            continue
        reps.setdefault(r["method"], {}).setdefault(q, []).append(int(r["duration(µs)"]) / 1e6)
    times = {m: {q: statistics.median(v) for q, v in d.items()} for m, d in reps.items()}
    # run_ce.log: `Executing query: <q>`, then each repetition's result as a one-cell table row `| <count> |`
    counts, cur = {}, None
    for line in open(os.path.join(run, "sya", "run_ce.log"), errors="replace"):
        m = re.match(r"Executing query: (\S+)", line)
        if m:
            cur = ours.get(m.group(1).lower())
            continue
        m = re.match(r"\|\s*(\d+)\s*\|\s*$", line)
        if m and cur:
            counts.setdefault(cur, set()).add(int(m.group(1)))
    nreps = {(m, q): len(v) for m, d in reps.items() for q, v in d.items()}
    return times, counts, sorted(unknown), nreps


def _audit_sya(run, exp, report):
    """Shredded Yannakakis: every query we share has 10 repetitions of both plans and the right count."""
    sya = sya_rows(run)
    if sya is None:
        report.append("sya: not in this run")
        return []
    times, counts, unknown, nreps = sya
    problems = []
    other = sorted({n for n in nreps.values() if n != 10})
    if other:
        problems.append(f"sya: repetitions {other} besides 10, e.g. {next(k for k, n in nreps.items() if n != 10)}")
    qs = sorted(set(times.get("Yannakakis", {})) | set(times.get("BinaryJoin", {})))
    wrong = [q for q in qs if counts.get(q) != {exp[q]}]
    report.append(f"sya    {len(qs)} of our queries ({len(wrong)} with a missing or wrong count); not in our corpus: "
                  f"{len(unknown)} {unknown[:6]}")
    if wrong:
        problems.append(f"sya: {len(wrong)} queries with a missing or wrong count, e.g. {wrong[0]}")
    for method in ("Yannakakis", "BinaryJoin"):
        missing = [q for q in qs if q not in times.get(method, {})]
        if missing:
            problems.append(f"sya: {method} has no time for {len(missing)} queries, e.g. {missing[0]}")
    return problems


# --- audit -----------------------------------------------------------------------------------------------------------

def _summary(run):
    """{(phase, system): completed} as the kit counted them in summary.tsv."""
    return {(r["phase"], r["system"].removeprefix("ssb_sf10-")): int(r["completed"])
            for r in csv.DictReader(open(os.path.join(run, "summary.tsv")), delimiter="\t")}


def audit(run, timing, memory, micro):
    """(problems, report lines). A problem is anything that makes a number untrustworthy: a wrong or missing count, a
    failed query, other repetitions than 5 warm-ups + 10 runs, missing per-part times, a failed memory run, -o
    checksums that are unstable or differ between systems, a failed microbenchmark cell, or the kit's summary.tsv
    disagreeing with the result files. A system the kit's summary does not list (run separately, after the run, on
    the same machine and database) is reported, not a problem."""
    problems, report, summary = [], [], _summary(run)
    by = {}
    for r in timing:
        by.setdefault((r["phase"], r["system"]), []).append(r)
    for (phase, system), rs in sorted(by.items()):
        done = [r for r in rs if r["status"] != "failed"]
        statuses = {s: sum(r["status"] == s for r in rs) for s in sorted({r["status"] for r in rs})}
        report.append(f"timing {phase:9s} {system:24s} {len(rs):5d} queries  {statuses}")
        if (phase, system) not in summary:
            report.append(f"  {phase}/{system}: not in summary.tsv (run separately from the kit)")
        elif summary[(phase, system)] != len(done):
            problems.append(f"{phase}/{system}: {len(done)} executed, summary.tsv says {summary[(phase, system)]}")
        bad = [r for r in rs if r["status"] != "ok"]
        if bad:
            problems.append(f"{phase}/{system}: {len(bad)} not ok, e.g. {bad[0]['query']} {bad[0]['status']}")
        reps = {(r["warmups"], r["runs"]) for r in done}
        if reps != {("5", "10")}:
            problems.append(f"{phase}/{system}: repetitions {reps}, expected 5 warm-ups + 10 runs")
        if not is_competitor(system) and any(not r["parts"] for r in done):
            problems.append(f"{phase}/{system}: queries without per-part times")
    for r in memory:
        if r["exit"] != "0":
            problems.append(f"memory {r['phase']}/{r['system']}/{r['query']}: exit {r['exit']}")
    mb = {}
    for r in memory:
        mb[(r["phase"], r["system"])] = mb.get((r["phase"], r["system"]), 0) + 1
    report += [f"memory {p:9s} {s:24s} {n:5d} queries" for (p, s), n in sorted(mb.items())]
    problems += _audit_checksums(timing, report)
    problems += _audit_micro(micro, summary, report)
    problems += _audit_sya(run, expected_sizes(), report)
    return problems, report


def _audit_checksums(timing, report):
    """Full output (-o): every run of a query prints one checksum; it must be the same in every -o system."""
    output_systems = {(r["phase"], r["system"]) for r in timing if r["checksums"]}
    sums = {}
    for r in timing:
        if (r["phase"], r["system"]) in output_systems and r["status"] != "failed":
            sums.setdefault(r["query"], {})[r["system"]] = r["checksums"]
    differ = [q for q, d in sums.items() if any(len(c) != 1 for c in d.values()) or len({min(c) for c in d.values() if c}) != 1]
    systems = sorted({s for d in sums.values() for s in d})
    report.append(f"-o checksums: {len(sums)} queries, {len(sums) - len(differ)} equal in all of {systems}")
    return [f"-o checksums: {len(differ)} queries unstable, missing or not equal, e.g. {differ[0]}"] if differ else []


def _audit_micro(micro, summary, report):
    problems = [f"micro: {r['spec']} {r['system']} failed or data mismatch" for r in micro
                if r["time_exit"] != "0" or r["mem_exit"] != "0" or r["fingerprint"] == "MISMATCH" or r["mem"] is None]
    cells = {}
    for r in micro:
        cells[(r["shape"], r["consumer"])] = cells.get((r["shape"], r["consumer"]), 0) + 1
    for (shape, consumer), n in sorted(cells.items()):
        report.append(f"micro  {shape}-{consumer}: {n} cells")
        if summary.get(("micro", f"{shape}-{consumer}/timing")) != n:
            problems.append(f"micro {shape}-{consumer}: {n} cells, summary.tsv says {summary.get(('micro', f'{shape}-{consumer}/timing'))}")
    return problems


# --- the measurements the analysis uses ------------------------------------------------------------------------------

class Run:
    """A parsed and audited run. `time[(phase, system)]` = {query: median [s]} and `mem[(phase, system)]` = {query:
    bytes}, over every query that finished, with these derived entries:
      - ("count", "TCm"): Telescoping + Collapsing without count caching (measured in phase nocache as TCnc);
        likewise ("count", "Enc"/"IVnc"/"Tnc") for the other strategies without count caching.
      - EC and IVC (+ Collapsing) are measured on the bottom-insert queries only. On every other query their
        generated code is Eager's / Index Views' (identical files but for the registration flag), so their count(*)
        time there is E's / IV's. Their memory stays on the bottom-insert queries (it holds every maximum and
        blow-up, so max and blow-ups compare, sums do not)."""

    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(os.path.normpath(path)).removeprefix("paper-run-")
        exp = expected_sizes()
        timing, memory, self.micro = timing_rows(path, exp), memory_rows(path), micro_rows(path)
        self.problems, self.report = audit(path, timing, memory, self.micro)
        self.time, self.mem = {}, {}
        for r in timing:
            if r["median"] is not None:
                self.time.setdefault((r["phase"], r["system"]), {})[r["query"]] = r["median"]
        for r in memory:
            if r["mem"] is not None:
                self.mem.setdefault((r["phase"], r["system"]), {})[r["query"]] = r["mem"]
        self._derive()
        self.sya = sya_rows(path)   # None, or (times, counts, unknown queries, repetitions); see sya_rows

    def _derive(self):
        t, m = self.time, self.mem
        t[("count", "TCm")] = t[("nocache", "TCnc")]
        for c in ("Enc", "IVnc", "Tnc"):
            if ("nocache", c) in t:
                t[("count", c)] = t[("nocache", c)]
        for c, base in (("EC", "E"), ("IVC", "IV")):
            if ("count", c) in t and len(t[("count", c)]) < len(t[("count", base)]):
                bi = t[("count", c)]
                assert set(bi) == set(m[("count", c)]), f"{c}: timing and memory cover different queries"
                t[("count", c)] = {q: bi.get(q, t[("count", base)][q]) for q in t[("count", base)]}

    def has(self, phase, system):
        return (phase, system) in self.time

    def chain_lists(self):
        """{query: number of chain lists (stored chain references) in the generated Telescoping + Collapsing code},
        from the `// query-stats:` line of each generated file, collected by the kit into lists/query-stats-TC.tsv."""
        out = {}
        for line in open(os.path.join(self.path, "lists", "query-stats-TC.tsv")):
            out[line.split("\t")[0]] = int(re.search(r"storedChainLists=(\d+)", line).group(1))
        return out

    def corollary_classes(self):
        """{query: linear | final | breaker}: whether the corollary on linear size applies to the Telescoping + Collapsing
        code. `linear`: no operator requires a node below the root of its pipeline's f-tree; `final`: only pipelines
        that feed the result do; `breaker`: some pipeline that builds a stored tree does. From the `corollaryClass=`
        field of the `// query-stats:` line (CodegenFactorized::close), collected into lists/query-stats-TC.tsv.
        None for a run whose engine does not emit the field yet."""
        out = {}
        for line in open(os.path.join(self.path, "lists", "query-stats-TC.tsv")):
            m = re.search(r"corollaryClass=(\w+)", line)
            if not m:
                return None
            out[line.split("\t")[0]] = m.group(1)
        return out

    def part_peaks(self, system, query):
        return part_peaks(self.path, system, query)
