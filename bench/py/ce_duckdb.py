#!/usr/bin/env python3
"""
CE on DuckDB, with the measurement rules of factDB's CE runs (bench/paper_collapsing_telescopes/run/paper-run.sh calls it).

    python3 -I bench/py/ce_duckdb.py --queries <list> --out <file> [--warmups 5] [--runs 10] [--timeout 1800]
                                     [--threads N] [--memory-limit 0] [--peak-memory] [--repo .]
                                     [--bench-dir bench/ce] [--query-dir <bench-dir>/queries]   (SSB: bench/ssb/sf10 twice)

- All CE tables (bench/ce/schema.sql + load_duckdb.sql) are loaded once into an in-memory database; every query of
  <list> (one name per line, e.g. the queries benchAll ran) then runs W + R times.
- No spilling: temp_directory is empty, so a query over the memory limit fails with an out-of-memory error instead of
  writing to disk. --memory-limit 0 (default) sets the limit to the machine's RAM, i.e. no cap of our own.
- Timeout per query (all its runs together): the query is interrupted, recorded with `exit: 124` and the run goes on.
  An error (e.g. out of memory) is recorded with `exit: 1` and its message; the run goes on.
- --peak-memory: before each query the process's peak RSS (VmHWM) is reset (/proc/self/clear_refs, as benchAll's
  --peakMemory does at every part border); after the query `[byte] peak memory:` reports VmHWM minus the RSS before
  the query, i.e. peak RSS minus RSS after loading.
- Output per query, in the format bench/py/parse_raws.py and the kit's summaries read:
      queryname: <q>
      <result rows>
      [s] execution: (W warmups, R runs, <min> min, <max> max, <median> median, ...)
     [byte] peak memory: <bytes> median           (--peak-memory only)
      exit: <0|1|124>
  Resumable: a query whose block in <out> already has an `exit:` line is skipped, so after a crash the same call
  continues behind the query that killed it (the kit records that one as `exit: killed`).
"""
import argparse
import os
import re
import statistics
import sys
import threading
import time

import duckdb

# query name prefix -> table name prefix (job queries read the imdb tables)
DATASETS = {"dblp": "dblp", "epinions": "epinions", "hetio": "hetio", "job": "imdb", "watdiv": "watdiv", "yago": "yago"}


def parse_queries(query_dir):
    """queryname -> SQL text, from bench/ce/queries/*.sql (\\set queryname <q>, then one statement ending in ';')."""
    queries = {}
    for name in sorted(os.listdir(query_dir)):
        if not name.endswith(".sql"):
            continue
        current, text = None, []
        with open(os.path.join(query_dir, name)) as f:
            for line in f:
                stripped = line.strip()
                if stripped.startswith("\\set queryname "):
                    current, text = stripped.split()[2], []
                elif not stripped or stripped.startswith("--") or stripped.startswith("\\"):
                    continue
                elif current is not None:
                    text.append(stripped)
                    if stripped.endswith(";"):
                        queries[current] = " ".join(text)
                        current, text = None, []
    return queries


def statements(path, tables=None):
    """The statements of a load/schema script (lines ending in ';', comments and backslash commands skipped); with
    `tables` (a set of table name prefixes) only the statements on those tables."""
    buf = []
    with open(path) as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("--") or s.startswith("\\"):
                continue
            buf.append(s)
            if s.endswith(";"):
                stmt = " ".join(buf)
                buf = []
                m = re.match(r"(?:create table|copy)\s+([a-z]+)", stmt, re.I)
                if tables is None or (m and m.group(1).lower() in tables):
                    yield stmt


def status_kib(field):
    with open("/proc/self/status") as f:
        for line in f:
            if line.startswith(field + ":"):
                return int(line.split()[1])
    return 0


def reset_peak():
    with open("/proc/self/clear_refs", "w") as f:
        f.write("5")


def done_queries(out):
    done, q = set(), None
    if os.path.exists(out):
        with open(out) as f:
            for line in f:
                if line.startswith("queryname: "):
                    q = line.split()[1]
                elif line.startswith("exit: ") and q:
                    done.add(q)
    return done


def record(times, warmups):
    runs = times[warmups:]
    med = statistics.median(runs)
    mad = statistics.median([abs(t - med) for t in runs])
    rel = 100.0 * mad / med if med else 0.0
    avg = sum(runs) / len(runs)
    sdev = statistics.pstdev(runs)
    return (f" [s] execution: ({warmups} warmups, {len(runs)} runs, {min(runs):.7f} min, {max(runs):.6f} max, "
            f"{med:.6f} median, {rel:.6f}% relMAD, {avg:.6f} avg, {sdev:.6f} sdev)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--queries", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--warmups", type=int, default=5)
    ap.add_argument("--runs", type=int, default=10)
    ap.add_argument("--timeout", type=float, default=1800)
    ap.add_argument("--threads", type=int, default=os.cpu_count())
    ap.add_argument("--memory-limit", default="0", help="DuckDB memory_limit; 0 = the machine's RAM (no own cap)")
    ap.add_argument("--peak-memory", action="store_true")
    ap.add_argument("--repo", default=".")
    ap.add_argument("--bench-dir", default="bench/ce", help="schema.sql and load_duckdb.sql (or load.sql); bench/ssb/sf10 for SSB")
    ap.add_argument("--query-dir", default=None, help="the *.sql files with \\set queryname; default <bench-dir>/queries")
    ap.add_argument("--only-needed-tables", action="store_true",
                    help="load only the datasets of the listed queries (for dry runs; the paper run loads all of CE)")
    args = ap.parse_args()

    os.chdir(args.repo)  # load_duckdb.sql reads bench/data/ce/*.csv relative to the repository
    wanted = [q.strip() for q in open(args.queries) if q.strip()]
    qdir = args.query_dir or os.path.join(args.bench_dir, "queries")
    sql = parse_queries(qdir)
    missing = [q for q in wanted if q not in sql]
    if missing:
        sys.exit(f"{len(missing)} queries of {args.queries} not in {qdir}, e.g. {missing[0]}")
    done = done_queries(args.out)
    todo = [q for q in wanted if q not in done]
    out = open(args.out, "a", buffering=1)

    con = duckdb.connect(":memory:")
    limit = args.memory_limit
    if limit == "0":
        limit = f"{os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') // (1 << 20)}MB"
    con.execute(f"SET threads={args.threads}")
    con.execute(f"SET memory_limit='{limit}'")
    con.execute("SET temp_directory=''")  # no spilling: over the limit is an error, not disk traffic
    if args.peak_memory:
        # Memory pass only: give freed memory back to the OS after every task, so a query's peak RSS is its own and not
        # hidden by memory an earlier query left in the allocator. The timing pass keeps DuckDB's default.
        con.execute("SET allocator_flush_threshold='0B'")
    settings = {s: con.execute(f"select current_setting('{s}')").fetchone()[0]
                for s in ("threads", "memory_limit", "temp_directory", "max_temp_directory_size", "allocator_flush_threshold")}
    out.write(f"# duckdb {duckdb.__version__} settings {settings} queries {len(wanted)} done {len(done)}\n")

    t0 = time.time()
    tables = {DATASETS[q.split("_")[0]] for q in wanted} if args.only_needed_tables else None
    load_script = os.path.join(args.bench_dir, "load_duckdb.sql")
    if not os.path.exists(load_script):
        load_script = os.path.join(args.bench_dir, "load.sql")
    for s in statements(os.path.join(args.bench_dir, "schema.sql"), tables):
        con.execute(s)
    for s in statements(load_script, tables):
        con.execute(s)
    out.write(f"# load: {time.time() - t0:.1f} s, rss after load {status_kib('VmRSS') * 1024} byte\n")

    for q in todo:
        out.write(f"queryname: {q}\n")
        timer_fired = threading.Event()

        def interrupt():
            timer_fired.set()
            con.interrupt()

        timer = threading.Timer(args.timeout, interrupt)
        if args.peak_memory:
            reset_peak()
        rss0 = status_kib("VmHWM") * 1024  # right after the reset: the RSS the peak starts from
        times, rows, rc, err = [], None, 0, ""
        timer.start()
        try:
            for _ in range(args.warmups + args.runs):
                start = time.perf_counter()
                res = con.execute(sql[q]).fetchall()
                times.append(time.perf_counter() - start)
                rows = res[0][0] if len(res) == 1 and len(res[0]) == 1 else res
        except duckdb.InterruptException:
            rc = 124
        except duckdb.Error as e:
            rc, err = (124 if timer_fired.is_set() else 1), str(e).splitlines()[0][:300]
        finally:
            timer.cancel()
            timer.join()
        peak = status_kib("VmHWM") * 1024 - rss0 if args.peak_memory else None
        if rows is not None:
            out.write(f"{rows}\n")
        if rc == 0:
            out.write(record(times, args.warmups) + "\n")
        elif err:
            out.write(f"error: {err}\n")
        if peak is not None:
            out.write(f" [byte] peak memory: ({peak} median)\n")
        out.write(f"exit: {rc}\n")
    out.write("# done\n")


if __name__ == "__main__":
    main()
