#!/usr/bin/env bash
# These flags run without Collapsing; add `k` (benchAll -k) to measure with Collapsing.
set -euo pipefail

# ---------------------------------------------------------------------------
# Full benchmark pipeline for the figures of the earlier paper, "The Data World Is Not Flat" (bench/tex/*.tex):
#   1. Artificial benchmarks (Python runners + bash script)  -> runtimes_micro
#   2. CE benchmarks         (Python runner  + bash scripts) -> runtimes_benchmarks, ablation
#   3. SSB benchmark, SF 10 (Python runner + bash script) -> runtimes_benchmarks
#
# Usage: bench/scripts/fact_paper_all.sh [--check]
#   --check   only verify that every prerequisite (data, competitor systems, Python packages) is present
#
# Every prerequisite is checked before anything runs, so a missing one fails now and not hours into the run.
# The one-time setup that provides them: scripts/bench/setup.sh, pip install -r requirements.txt.
# ce.sh runs `git restore factDB/gen`: run this in a worktree, not in a checkout with edited generated files.
# ---------------------------------------------------------------------------

cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

check_only=false
for arg in "$@"; do
  case "$arg" in
    --check) check_only=true ;;
    *) echo "Usage: $0 [--check]"; exit 1 ;;
  esac
done

# --- prerequisites -----------------------------------------------------------
missing=()
need_dir() { # a directory that has to exist and must not be empty
  if [[ ! -d "$1" || -z "$(ls -A "$1" 2>/dev/null)" ]]; then missing+=("$1 ($2)"); fi
}

if [[ -f venv/bin/activate ]]; then
  source ./venv/bin/activate
else
  missing+=("venv (python3 -m venv venv && pip install -r requirements.txt)")
fi
for module in duckdb kuzu numpy pandas matplotlib; do
  if ! python3 -c "import $module" 2>/dev/null; then missing+=("python package $module (pip install -r requirements.txt)"); fi
done

# micro: every dataset the Python runners list; artificial.sh reads the same directories
if ! micro_missing=$(python3 - <<'EOF'
import os
from bench.py.experiment import run_alphaZipf, run_scaleUniform
for name, module in (("alphaZipf", run_alphaZipf), ("scaleUniform", run_scaleUniform)):
    absent = [path for _, path in module.QUERIES if not os.path.isfile(os.path.join(path, "load.sql"))]
    if absent:
        print(f"{name} data: {len(absent)} of {len(module.QUERIES)} datasets, e.g. {absent[0]} (scripts/bench/setup.sh)")
EOF
); then
  micro_missing="the dataset lists of bench/py/experiment/run_{alphaZipf,scaleUniform}.py (could not be read)"
fi
while IFS= read -r line; do
  if [[ -n "$line" ]]; then missing+=("$line"); fi
done <<< "$micro_missing"
need_dir bench/data/ce "bench/ce/setup.sh"
need_dir bench/data/ssb/sf10 "bench/ssb/setup.sh 10"
if [[ ! -f factDB/gen/estimates.db ]]; then missing+=("factDB/gen/estimates.db (cached plans for CE and SSB)"); fi

# competitor systems (bench/py/drivers)
if [[ ! -x fbench ]]; then missing+=("./fbench (scripts/bench/load_fdb.sh)"); fi
if [[ ! -d LMFAO/runtime/cpp ]]; then missing+=("LMFAO (scripts/bench/load_lmfao.sh)"); fi
if ! command -v docker >/dev/null; then
  missing+=("docker (umbra, umbra_le)")
else
  for image in umbradb/umbra:25.07.1 umbra-release:7be3269b0; do
    if ! docker image inspect "$image" >/dev/null 2>&1; then missing+=("docker image $image (scripts/bench/setup.sh)"); fi
  done
fi

if [[ ${#missing[@]} -gt 0 ]]; then
  echo "Missing prerequisites, nothing was run:"
  printf '  - %s\n' "${missing[@]}"
  exit 1
fi
echo "==> All prerequisites present."
$check_only && exit 0

# --- run ---------------------------------------------------------------------
# --- artificial -------------------------------------------------------------
echo "==> [Artificial] Running Python experiments"
python3 -m bench.py.experiment.run_alphaZipf
python3 -m bench.py.experiment.run_scaleUniform

echo "==> [Artificial] Running bash benchmarks"
./bench/scripts/artificial.sh alphaZipf
./bench/scripts/artificial.sh scaleUniform

# --- CE ---------------------------------------------------------------------
echo "==> [CE] Running Python experiment"
python3 -m bench.py.experiment.run_ce

echo "==> [CE] Running bash benchmarks"
./bench/scripts/ce.sh CodegenFlat 5 10 --parts -- -pvbic
# the ablation figure's steps, including CodegenFactorized -pvbic
./scripts/ablation.sh 5 10
./bench/scripts/ce.sh CodegenFactorized 5 10 -- -pvbicn

# --- SSB ---------------------------------------------------------------------
# the paper evaluates SSB at scale factor 10 only
echo "==> [SSB SF 10] Running Python experiment"
python3 -m bench.py.experiment.run_ssb --sf 10

echo "==> [SSB SF 10] Running bash benchmark"
./bench/scripts/ssb.sh 10

echo "==> All benchmarks done."

python3 -m bench.py.parse_raws
