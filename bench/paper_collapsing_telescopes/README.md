# Collapsing Telescopes: how the evaluation is reproduced

Every number, table and figure input of the paper's evaluation comes from **one run** of one script on one machine,
from one commit, and from **one pipeline** that checks that run and produces the paper's files.

```
setup.sh            once per machine: data, cached plans, competitor systems, compiler check
   |
run/paper-run.sh    all experiments, ~24 h on a 64-thread Xeon, resumable   -> run directory (raw results)
   |
analysis/build.py   audit, then every number / table / CSV of the paper     -> output directory
```

## 1. Setup (`setup.sh`, once per machine)

### Prerequisites

`setup.sh` installs no system packages, so install these first:

- **To build FactDB:** the packages in the [top-level README](../../README.md#prerequisites), including `g++-15`.
- **For the scripts** (package names of Ubuntu 26.04):
  ```shell
  sudo apt-get install bc curl wget unzip zstd make patch python3-venv
  ```
- **Docker**, usable without `sudo`, for Umbra.
- **systemd user sessions** (`systemd-run --user --scope`): every query runs in a scope of its own. Over ssh, this may
  need `sudo loginctl enable-linger $USER` and a new login.
- **For Shredded Yannakakis:** [`rustup`](https://rustup.rs) and [`uv`](https://astral.sh/uv).
- **Hardware:** 150 GB of free disk (checked by `--check`). `--check` prints a note below 200 GB of RAM: queries run
  without a memory cap, Eager peaks at about 55 GB on `dblp_acyclic_216_03`, and the microbenchmark may use up to 160 GB
  (`MICRO_UNIFORM_MEM`).

### Running it

```
bench/paper_collapsing_telescopes/setup.sh [--sya <dir>]     # from the repository root
```

Fetches what can be fetched, skips what is in place, and ends with the kit's own check (`run/paper-run.sh <repo>
--check`), which lists whatever is still missing. It installs no system packages.

- **Data:** the CE corpus (`bench/data/ce`), SSB SF10.
- **Cached plans:** `factDB/gen/estimates.db`, fetched by `download.sh plans` (208 MB, 5.4 GB unpacked; needs `zstd`).
  It is used as it is and never regenerated; its sha256 goes into the run's metadata.
- **Compiler:** one compiler for every build (`PAPER_RUN_CXX`, default `g++-15`).
- **DuckDB 2.0.0** (Python venv), without spilling.
- **Umbra:** the Docker image, used in three configurations (section 2).
- **Shredded Yannakakis:** the authors' reproducibility repository at commit `2d75c967` (cloned to `external/sya`, or
  `--sya`; the kit reads `PAPER_RUN_SYA`) and Rust nightly. Its CE data (`benchmarks/ce/parquet-zstd`) comes from
  the authors' `setup.sh`, which `setup.sh` runs with three deviations from their README: a Python 3.10 venv (`uv`),
  the DuckDB fork built with `CXXFLAGS="-include cstdint"`, and the committed plans (no `run_queries.sh`). Log:
  `<sya>/setup.log`.

**What ends up outside the repository:** the Umbra image in Docker's storage (`docker rmi umbra-release:7be3269b0`
removes it), the Rust nightly toolchain (normally in `~/.rustup`), and the caches of cargo, uv, pip and ccache (normally
in `~/.cargo` and `~/.cache`). Everything else stays inside: data in `bench/data/`, plans and generated code in
`factDB/gen/`, builds in `cmake-build-release/`, Shredded Yannakakis in `external/sya/`, results in `sweeps/`.

## 2. The run (`run/paper-run.sh <repo>`)

`<repo>` is a clean checkout of the commit to measure. Results go to `<repo>/sweeps/paper-run-<sha>/`; `progress.log`
there says where the run is. Each phase is resumable: a finished phase leaves `<phase>.done` and is skipped next time.
`--only <phase>` and `--from <phase>` run part of it; `--dry-run` runs a few queries per family with a memory cap, to try
the whole script on a workstation.

**Starting a run, step by step** (on the measurement machine, from the repository root of `<repo>`):

1. Check out exactly the commit to measure: `git checkout --detach <sha>`. Tracked files must be unmodified; `--check`
   refuses otherwise (`git checkout -- factDB/gen` undoes the byproducts an earlier `benchAll` run left).
2. Once per machine: `bench/paper_collapsing_telescopes/setup.sh` (section 1).
3. `bench/paper_collapsing_telescopes/run/paper-run.sh "$PWD" --check` until it prints no `MISSING`.
4. Start it detached, so it survives logging out (it writes its own log, `progress.log`):
   `nohup bench/paper_collapsing_telescopes/run/paper-run.sh "$PWD" > /dev/null 2>&1 &`
   (with `PAPER_RUN_SYA=<dir>` in front if the Shredded Yannakakis checkout is not `external/sya`).
5. While it runs: keep the machine otherwise idle, and **never start a second run or any other `benchAll` in the same
   checkout**. They share the build directory and `factDB/gen/query/`, so one run would compile the other's
   generated code, and both runs' timings would be wrong.
6. Watch `tail sweeps/paper-run-<sha>/progress.log`. A phase that fails logs `phase <p> did not finish`. The run goes
   on and ends with `PAPER_RUN_DONE`. To repeat a phase, fix the cause, then either restart the same command (finished
   phases are skipped) or use `--only <p>`.
7. Afterwards: run the pipeline on `sweeps/paper-run-<sha>/` (section 3).

**Rules for every system:** one 30 min limit per query (all warm-ups and runs together), no memory cap, 5 warm-ups and
10 measured runs, timing and memory in separate passes. An out-of-memory kill, timeout, crash or wrong result is
recorded once and never retried.

### Our variants

| name | what | flags (`benchAll`) |
|---|---|---|
| F | Flat (binary joins, no factorization) | `CodegenFlat -pvbic` |
| E | Eager expansion | `CodegenFactorized -pvbicg` |
| IV | Index Views | `CodegenFactorized -pvbichg` |
| T | Telescoping | `CodegenFactorized -pvbichlg` |
| TC | Telescoping + Collapsing | `CodegenFactorized -pvbichlkg` |
| EC, IVC | Eager / Index Views + Collapsing (bottom-insert queries only) | `-pvbickg`, `-pvbichkg` |
| `nc` suffix | without count caching (TCnc, Tnc, IVnc, Enc) | the same without `c` |
| `o` suffix | full output: every result tuple into a count and a checksum (Fo, Eo, IVo, To, TCo) | `o` added |
| `u` suffix | the unchained hash table instead of the chaining one (Tu, Fu, IVou, Tou) | `u` added |

Flags: `p` parallel, `v` validate the result size, `b` bottom inserts, `i` inline, `c` count caching, `h` Index Views,
`l` Telescoping, `k` Collapsing, `o` full output, `u` unchained table, `g` no effect (kept for scripts). The full list is
in the top-level `README.md`.

### Phases

| # | phase | what | paper |
|---|---|---|---|
| 0 | `check` | prerequisites only | – |
| 1 | `build` | one `benchAll` per variant; DuckDB and Umbra databases | – |
| 2 | `count` | CE `count(*)`: timing of F E IV T TC EC IVC, DuckDB, and Umbra in three configurations (below); memory of our variants | main comparison, ablation, overview and family tables |
| 3 | `output` | CE full output: timing of Fo Eo IVo To TCo; memory of Fo and TCo | full-output numbers |
| 4 | `nocache` | TCnc Tnc IVnc Enc timing | ablation without count caching |
| 5 | `ucount` | unchained table, timing only: Tu Fu (`count(*)`), IVou Tou (full output) | unchained-table paragraph |
| 6 | `micro` | microbenchmark (uniform chains, `bench/scripts/chains.sh`): F E IV T EC IVC TC | microbenchmark figure |
| 7 | `ssb` | SSB SF10: F E IV T TC timing and memory; Umbra and Umbra L&E timing | SSB row |
| 8 | `sya` | Shredded Yannakakis on the acyclic CE queries: its own `run.sh`, 10 runs per plan, both plans (Yannakakis, binary joins) | comparison with Shredded Yannakakis |
| 9 | `summary` | per system: queries run / timed out / killed / wrong; `meta.json` per phase | audit input |

**Umbra configurations** (`bench/py/ce_umbra_le.py --le-config`; one database, loaded with the image's defaults):

| config | result file | in the paper |
|---|---|---|
| `none`: the image's defaults | `umbra_le.txt` | "Umbra" (CE and SSB) |
| `official`: Birler et al.'s lookup & expand configuration, from their reproducibility repository | `umbra_le_official.txt` | "Umbra L&E" (CE and SSB) |
| `denseht`: as `official`, but lookup & expand off and the dense hash table on | `umbra_le_denseht.txt` | the hash table without delayed expansions (CE, total time) |

### Checking a change to the kit without running anything

```
run/check-commands.sh <old paper-run.sh> <its path in the repo> <its helper dir> old.log
run/check-commands.sh run/paper-run.sh bench/paper_collapsing_telescopes/run/paper-run.sh bench/paper_collapsing_telescopes/run new.log
diff old.log new.log        # add --dry-run to both calls for the dry run
```

`check-commands.sh` runs the kit in a temporary fake repository in which every program it starts (`benchAll`, cmake,
git, docker, systemd-run, python3, DuckDB, Umbra, `run-family.sh`, `measure-memory.sh`, `chains.sh`, the Shredded
Yannakakis runner) is a stub that only logs its call. The kit's own logic runs for real, nothing is built or measured,
and the log holds every command the kit would issue, in order. The difference between two logs is exactly what a change
does to a run.

## 3. The pipeline (`analysis/build.py`)

```
python3 bench/paper_collapsing_telescopes/analysis/build.py --run <run directory> --out <dir>
```

It parses the run, **audits it first** (writes `AUDIT.txt`, stops on any problem), then computes everything. Every
phase is read from the run directory, including the unchained table (`ucount/`) and Shredded Yannakakis (`sya/`); a
run without `sya/` (a dry run) simply has no Shredded Yannakakis numbers.

| file | role |
|---|---|
| `analysis/rundata.py` | parse a run directory and audit it; the run layout is described at its top |
| `analysis/queries.py` | ground-truth result sizes, base tables, input rows, shrinking/expanding split |
| `analysis/paper_numbers.py` | every number of the text, as a LaTeX macro `\ev...` with a comment that defines it |
| `analysis/tables.py` | the overview and the per-family table |
| `analysis/figures.py` | the figures' CSVs |
| `analysis/build.py` | the entry point |
| `analysis/inputs/` | static input (base-table row counts), with a note on its origin |

## 4. How a result is validated

Each layer checks something different; a number reaches the paper only if all of them pass.

1. **Ground truth.** Every query file has `-- Result size: N`, the exact result size.
2. **Our variants check themselves (`-v`).** Each generated query compares its `count(*)` with that size and aborts
   on a mismatch (exit 134).
3. **Exit codes.** The kit records each failed query as `paper-run: <query> exit <code>`: 124 timeout, 134 wrong
   count, 137 out of memory. The audit treats any such line as a problem.
4. **Competitors.** DuckDB's and Umbra's counts come from a separate, untimed pass, compared with the same
   `-- Result size`. Shredded Yannakakis asserts that its two plans give equal results; its counts are compared with
   ours.
5. **Full output.** Every system prints a checksum over all result tuples. It must be stable across the runs and equal
   to Flat's for every query.
6. **Audit (`rundata.audit`).** Every query of every system is `ok`; every timing has 5 warm-ups and 10 runs; our
   variants have per-part times; every memory run exits 0; every microbenchmark cell ran on the same data; the kit's
   summary agrees with the result files.

## 5. Results of the paper

The run the paper reports can be downloaded (18 MB, 0.8 GB unpacked), so `build.py` reproduces every
number without running anything:

```
bench/paper_collapsing_telescopes/download.sh results     # into bench/results/paper_collapsing_telescopes/
python3 bench/paper_collapsing_telescopes/analysis/build.py --run bench/results/paper_collapsing_telescopes --out <dir>
```

The archive holds the files `build.py` reads, plus the run's logs and metadata. The user name and the machine name in
them are replaced by `X`.
