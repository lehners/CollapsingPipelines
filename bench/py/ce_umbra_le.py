#!/usr/bin/env python3
"""
CE on Umbra LE (docker image umbra-release:7be3269b0, as bench/py/drivers/umbra_le.py), with the rules of the frozen
paper run (bench/paper_collapsing_telescopes/run/paper-run.sh calls it).

    python3 -I bench/py/ce_umbra_le.py load  --db <dir> [--repo .] [--only-needed-tables --queries <list>]
    python3 -I bench/py/ce_umbra_le.py run   --db <dir> --queries <list> --out <file> [--family <regex>]
                                             [--warmups 5] [--runs 10] [--timeout 1800] [--docker-memory 16g]
    python3 -I bench/py/ce_umbra_le.py check --db <dir> --queries <list> --out <tsv> [--timeout 1800]
    both: [--bench-dir bench/ce] [--query-dir <bench-dir>/queries]   (SSB: bench/ssb/sf10 for both)

- load: creates <dir>/umbra.db from bench/ce/schema.sql and loads bench/ce/load_umbra.sql into it (once per run).
- run: the queries of <list> (in list order; with --family only those matching it) in one container, with Umbra's own
  warmup/repeat loop (\\set warmup W, \\set repeat R), as paper 1's driver did. umbra_sql runs under `script`, i.e. on a
  pseudo-terminal: in a pipe it buffers stdout and stderr until it exits, so neither the running query nor the order of
  its lines would be known. On the terminal both are line-buffered and arrive as one stream in order:
  `queryname: <q> (...)` when a query starts, its result rows, `INFO: [s] execution: (...)` when its runs are done.
- Time limit per query (all its runs): when the running query started more than --timeout seconds ago, the container is
  killed, the query is recorded as `exit: 124`, and a new container runs the remaining queries. A container that dies
  otherwise (e.g. out of memory: 137) records its running query with the container's exit code. Never retried.
- No memory cap (docker's default); --docker-memory only for local dry runs. Umbra's own threads: all cores.
- Output per query, in the format the kit's summaries read:
      queryname: <q>
      <result rows>                                   (empty line: on a terminal umbra_sql prints no rows, so Umbra's
                                                       counts are not checked here)
      [s] execution: (...)                            (Umbra's line, `INFO:` stripped)
      exit: <0|124|rc>
  Resumable: queries with an `exit:` line in <out> are skipped. <out> starts with `# warmups W runs R`.
- check: Umbra's counts, since run cannot see them. Every query of <list> once (\\set repeat 1), in one container whose
  stdout is a pipe: there umbra_sql prints each result (`count`, then the value) after `queryname: <q>`. Writes
  <out>: query, Umbra's count, the file's `-- Result size`, ok|MISMATCH|no-result|no-expected. The whole container has
  --timeout seconds; queries without a result then are `no-result`. Exit 1 if any query is not ok.
"""
import argparse
import os
import re
import subprocess
import sys
import threading
import time
import uuid

IMAGE = "umbra-release:7be3269b0"
# --le-config: Umbra settings passed as `docker run -e X=...` for run and check (not load).
# "none" (default): the image's defaults (joinorder a: DPhyp with binary hash joins, no lookup & expand).
LE_CONFIGS = {"none": {}}
# "official": L&E as in Birler et al.'s reproducibility repo, scripts/benchmark.sh (UMBRA_VERSIONNOTE
# v18.base.lookup.filter.agg), without the UMBRA_ prefix its bin/sql strips; UMBRA_VERBOSITY only adds INFO lines.
LE_CONFIGS["official"] = {"JOINORDER": "L", "EAGERAGGOVERHEAD": "4", "LOOKUPFILTER": "1", "EXPAND3": "1",
                          "COMPILATIONMODE": "o", "OPTIMIZER_INDEXOVERHEAD": "999999999", "INDEX_METHOD": "U",
                          "DATABASE_QUERYBUFFERSIZE": "50G"}
# "official-noagg": the same, eager aggregation off as that script documents (EAGERAGGOVERHEAD=99999999999).
LE_CONFIGS["official-noagg"] = {**LE_CONFIGS["official"], "EAGERAGGOVERHEAD": "99999999999"}
# "denseht": the same, but lookup & expand off and the dense hash table on, as documented there
# ("To disable lookup&expand but enable dense hash table": JOINORDER=a, SLOOKUPIFY=1).
LE_CONFIGS["denseht"] = {**LE_CONFIGS["official"], "JOINORDER": "a", "SLOOKUPIFY": "1"}
# "none-o": the image's defaults (as "none") but optimized compilation before execution (COMPILATIONMODE=o), so the
# measured execution time contains no adaptive JIT upgrades (the default "Auto" resolves to Adaptive); as in "official".
LE_CONFIGS["none-o"] = {"COMPILATIONMODE": "o"}
DATASETS = {"dblp": "dblp", "epinions": "epinions", "hetio": "hetio", "job": "imdb", "watdiv": "watdiv", "yago": "yago"}


def parse_expected(query_dir):
    """queryname -> the first `-- Result size: N` line after its `\\set queryname` (commented-out queries skipped)."""
    expected, current = {}, None
    for name in sorted(os.listdir(query_dir)):
        if name.endswith(".sql"):
            for line in open(os.path.join(query_dir, name)):
                s = line.strip()
                if s.startswith("\\set queryname "):
                    current = s.split()[2]
                elif s.startswith("--\\set queryname "):
                    current = None  # a commented-out query: its `-- Result size` is not the previous query's
                elif s.startswith("-- Result size:") and current is not None:
                    expected[current] = int(s.split(":")[1])
                    current = None  # only the first size after the name
    return expected


def parse_queries(query_dir):
    queries = {}
    for name in sorted(os.listdir(query_dir)):
        if not name.endswith(".sql"):
            continue
        current, text = None, []
        with open(os.path.join(query_dir, name)) as f:
            for line in f:
                s = line.strip()
                if s.startswith("\\set queryname "):
                    current, text = s.split()[2], []
                elif not s or s.startswith("--") or s.startswith("\\"):
                    continue
                elif current is not None:
                    text.append(s)
                    if s.endswith(";"):
                        queries[current] = " ".join(text)
                        current, text = None, []
    return queries


def filtered(path, tables):
    out = []
    for line in open(path):
        s = line.strip()
        if not s or s.startswith("--"):
            continue
        m = re.match(r"(?:create table|copy)\s+([a-z]+)", s, re.I)
        if tables is None or (m and m.group(1).lower() in tables):
            out.append(s)
    return "\n".join(out) + "\n"


def docker(cmd, db, repo, memory, name=None, stdin=False, env=None):
    args = ["docker", "run", "--rm", "--init", "-u", f"{os.getuid()}:{os.getgid()}",
            "-v", f"{os.path.abspath(db)}:/var/db", "-v", f"{os.path.abspath(repo)}/bench/data:/var/data/bench/data:ro",
            "-w", "/var/data"]
    if stdin:
        args.append("-i")
    if memory:
        args += ["--memory", memory, "--memory-swap", memory]
    if name:
        args += ["--name", name]
    for k, v in (env or {}).items():
        args += ["-e", f"{k}={v}"]
    return args + [IMAGE] + cmd


def load(args):
    os.makedirs(args.db, exist_ok=True)
    tables = None
    if args.only_needed_tables:
        tables = {DATASETS[q.strip().split("_")[0]] for q in open(args.queries) if q.strip()}
    t0 = time.time()
    load_script = os.path.join(args.bench_dir, "load_umbra.sql")
    if not os.path.exists(os.path.join(args.repo, load_script)):
        load_script = os.path.join(args.bench_dir, "load.sql")
    for script, extra in ((os.path.join(args.bench_dir, "schema.sql"), ["-createdb"]), (load_script, [])):
        r = subprocess.run(docker(["umbra_sql"] + extra + ["/var/db/umbra.db"], args.db, args.repo, args.docker_memory,
                                  stdin=True),
                           input=filtered(os.path.join(args.repo, script), tables), text=True, capture_output=True)
        if r.returncode != 0 or "ERROR" in r.stdout + r.stderr:
            sys.exit(f"umbra load of {script} failed ({r.returncode}): {(r.stdout + r.stderr)[-2000:]}")
    print(f"umbra_le load: {time.time() - t0:.1f} s into {args.db}")


def done_queries(out):
    done, q = set(), None
    if os.path.exists(out):
        for line in open(out):
            if line.startswith("queryname: "):
                q = line.split()[1]
            elif line.startswith("exit: ") and q:
                done.add(q)
    return done


def run(args):
    qdir = args.query_dir or os.path.join(args.bench_dir, "queries")
    sql = parse_queries(os.path.join(args.repo, qdir))
    wanted = [q.strip() for q in open(args.queries) if q.strip()]
    if args.family:
        wanted = [q for q in wanted if re.match(args.family, q)]
    missing = [q for q in wanted if q not in sql]
    if missing:
        sys.exit(f"{len(missing)} queries not in {qdir}, e.g. {missing[0]}")
    new = not os.path.exists(args.out) or os.path.getsize(args.out) == 0
    out = open(args.out, "a", buffering=1)
    if new:
        out.write(f"# warmups {args.warmups} runs {args.runs}\n")
    while True:
        todo = [q for q in wanted if q not in done_queries(args.out)]
        if not todo:
            break
        name = f"paper-run-umbra-{uuid.uuid4().hex[:10]}"
        script = os.path.join(args.db, f"{name}.sql")  # <db> is mounted as /var/db
        with open(script, "w") as f:
            f.write(f"\\set warmup {args.warmups}\n\\set repeat {args.runs}\n")
            f.write("".join(f"\\set queryname {q}\n\\show queryname\n{sql[q]}\n" for q in todo))
        cmd = ["script", "-qfec", f"umbra_sql /var/db/umbra.db < /var/db/{name}.sql", "/dev/null"]
        proc = subprocess.Popen(docker(cmd, args.db, args.repo, args.docker_memory, name, env=LE_CONFIGS[args.le_config]),
                                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        state = {"running": None, "since": time.time(), "killed": None}

        def watchdog():
            while proc.poll() is None:
                time.sleep(1)
                q = state["running"]
                if q and state["killed"] is None and time.time() - state["since"] > args.timeout:
                    state["killed"] = q
                    subprocess.run(["docker", "kill", name], capture_output=True)

        threading.Thread(target=watchdog, daemon=True).start()
        rows = None
        for raw in proc.stdout:
            line = raw.rstrip("\r\n")
            if line.startswith("queryname: "):
                state["running"], state["since"], rows = line.split()[1], time.time(), None
            elif "[s] execution:" in line and state["running"]:
                q = state["running"]
                out.write(f"queryname: {q}\n{rows if rows is not None else ''}\n {line[line.index('[s] execution:'):]}\nexit: 0\n")
                state["running"] = None
            elif state["running"] and re.fullmatch(r"\d+", line.strip()):
                rows = line.strip()
            elif "ERROR" in line or "error" in line.lower():
                print(f"umbra: {line}", file=sys.stderr)
        rc = proc.wait()
        os.unlink(script)
        q = state["running"]
        if q is not None:
            if q == state["killed"]:
                out.write(f"queryname: {q}\nexit: 124\n")
            else:
                out.write(f"queryname: {q}\nerror: container exit {rc}\nexit: {rc if rc else 'failed'}\n")
        elif rc != 0:
            sys.exit(f"umbra container exit {rc} outside a query")
        elif len(todo) and not done_queries(args.out) >= set(todo):
            sys.exit("umbra ended without running every query (a query failed to parse?)")
    out.write("# done\n")


def check(args):
    qdir = os.path.join(args.repo, args.query_dir or os.path.join(args.bench_dir, "queries"))
    sql, expected = parse_queries(qdir), parse_expected(qdir)
    wanted = [q.strip() for q in open(args.queries) if q.strip()]
    missing = [q for q in wanted if q not in sql]
    if missing:
        sys.exit(f"{len(missing)} queries not in {qdir}, e.g. {missing[0]}")
    name = f"paper-run-umbra-check-{uuid.uuid4().hex[:10]}"
    script = os.path.join(args.db, f"{name}.sql")
    with open(script, "w") as f:
        f.write("\\set warmup 0\n\\set repeat 1\n")
        f.write("".join(f"\\set queryname {q}\n\\show queryname\n{sql[q]}\n" for q in wanted))
    cmd = ["sh", "-c", f"umbra_sql /var/db/umbra.db < /var/db/{name}.sql"]
    try:
        r = subprocess.run(docker(cmd, args.db, args.repo, args.docker_memory, name, env=LE_CONFIGS[args.le_config]),
                           stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, timeout=args.timeout)
        stdout = r.stdout
    except subprocess.TimeoutExpired as e:
        subprocess.run(["docker", "kill", name], capture_output=True)
        stdout = e.stdout.decode() if isinstance(e.stdout, bytes) else (e.stdout or "")
    finally:
        os.unlink(script)
    # stdout: `queryname: <q> (...)`, then the result: a header line and one value line
    counts, q, lines = {}, None, []
    for line in stdout.splitlines() + ["queryname: "]:
        if line.startswith("queryname: "):
            if q is not None and len(lines) >= 2 and lines[-1].strip().isdigit():
                counts[q] = int(lines[-1].strip())
            q, lines = (line.split()[1] if len(line.split()) > 1 else None), []
        else:
            lines.append(line)
    bad = 0
    with open(args.out, "w") as out:
        out.write("query\tumbra\texpected\tstatus\n")
        for q in wanted:
            got, exp = counts.get(q), expected.get(q)
            status = "no-result" if got is None else "no-expected" if exp is None else "ok" if got == exp else "MISMATCH"
            bad += status != "ok"
            out.write(f"{q}\t{'' if got is None else got}\t{'' if exp is None else exp}\t{status}\n")
    print(f"umbra check: {len(wanted) - bad} of {len(wanted)} ok ({args.out})")
    sys.exit(1 if bad else 0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("action", choices=["load", "run", "check"])
    ap.add_argument("--db", required=True)
    ap.add_argument("--repo", default=".")
    ap.add_argument("--bench-dir", default="bench/ce", help="schema.sql and load_umbra.sql (or load.sql); bench/ssb/sf10 for SSB")
    ap.add_argument("--query-dir", default=None, help="the *.sql files with \\set queryname; default <bench-dir>/queries")
    ap.add_argument("--queries")
    ap.add_argument("--out")
    ap.add_argument("--family")
    ap.add_argument("--warmups", type=int, default=5)
    ap.add_argument("--runs", type=int, default=10)
    ap.add_argument("--timeout", type=float, default=1800)
    ap.add_argument("--docker-memory", default=None, help="docker --memory, for local dry runs only")
    ap.add_argument("--only-needed-tables", action="store_true")
    ap.add_argument("--le-config", choices=list(LE_CONFIGS), default="none",
                    help="Umbra settings for run/check (see LE_CONFIGS); load always uses none")
    args = ap.parse_args()
    if args.action == "load" and args.le_config != "none":
        sys.exit("--le-config is for run and check only; load uses the image's defaults (as the official repo does)")
    if args.action == "load":
        load(args)
    elif args.action == "check":
        if not (args.queries and args.out):
            sys.exit("check needs --queries and --out")
        check(args)
    else:
        if not (args.queries and args.out):
            sys.exit("run needs --queries and --out")
        run(args)


if __name__ == "__main__":
    main()
