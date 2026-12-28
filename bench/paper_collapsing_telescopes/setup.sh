#!/bin/bash
# setup.sh [--sya <dir>]    (run from the repository root, once per machine)
#
# Prepares a machine for run/paper-run.sh: data, the cached plans, the Umbra image and the Shredded Yannakakis checkout,
# then runs the kit's own prerequisite check (run/paper-run.sh <repo> --check), which lists whatever is still missing.
# Each step skips what is already in place, so running it again is safe. Installs no system packages: missing commands
# are only reported (see "Prerequisites" in README.md, section 1).
#
#   --sya <dir>   where the Shredded Yannakakis checkout goes (default external/sya; the kit reads PAPER_RUN_SYA)
set -euo pipefail
SYA=${PAPER_RUN_SYA:-$PWD/external/sya}
while [ $# -gt 0 ]; do
   case $1 in
      --sya) SYA=$2; shift 2 ;;
      -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
      *) echo "unknown argument $1"; exit 2 ;;
   esac
done
[ -f bench/paper_collapsing_telescopes/run/paper-run.sh ] || { echo "run this from the repository root"; exit 2; }
REPO=$(pwd)
UMBRA_IMAGE=umbra-release:7be3269b0
SYA_URL=https://github.com/UHasselt-DSI-Data-Systems-Lab/code-reproducability-yannakakis-vldb2025
SYA_COMMIT=2d75c9670cd693378dc5f4fc72edc359dd4bb6d1
step() { echo; echo "== $*"; }

step "1. CE data (bench/data/ce) and its binary load cache"
bench/ce/setup.sh
# The .csv.tbl load cache is built by the kit's phase build (genTblFromCSV) when it is missing.

step "2. SSB data, SF10 (the paper) and SF1 (dry runs)"
for sf in 10 1; do
   if [ -s "bench/data/ssb/sf$sf/lineorder.tbl" ]; then echo "SSB SF$sf: present"; else bench/ssb/setup.sh "$sf"; fi
done

step "3. Umbra image $UMBRA_IMAGE (all three configurations run from it)"
if docker image inspect "$UMBRA_IMAGE" > /dev/null 2>&1; then echo "present"; else scripts/bench/setup_umbra_le.sh; fi

step "4. Cached plans"
# Used as it is: the paper's plans come from this file, so it is downloaded, never regenerated.
bench/paper_collapsing_telescopes/download.sh plans

step "5. Shredded Yannakakis checkout ($SYA, commit ${SYA_COMMIT:0:8})"
if [ ! -d "$SYA/.git" ]; then git clone "$SYA_URL" "$SYA"; fi
git -C "$SYA" checkout -q "$SYA_COMMIT"
git -C "$SYA" submodule update --init --recursive
command -v rustup > /dev/null && rustup toolchain install nightly --profile minimal || echo "MISSING: rustup (Rust nightly builds the runner)"
if [ -d "$SYA/benchmarks/ce/parquet-zstd" ]; then
   echo "CE data for Shredded Yannakakis: present"
elif ! command -v uv > /dev/null; then
   echo "MISSING: uv (https://astral.sh/uv), for the Python 3.10 venv of the Shredded Yannakakis data step"
else
   # The authors' setup.sh downloads the data (its download script calls `python`, so the venv must be active) and
   # builds their DuckDB fork, which only loads the data and is not measured. Python 3.10: newer ones cannot build
   # pandas 1.5.2. CXXFLAGS: fsst misses an include under GCC 15, and CMake reads it only on a fresh configure.
   # The plans stay the committed ones (query_plans/ce_duckdb/...): run_queries.sh would regenerate them.
   ( cd "$SYA" \
     && { [ -x .venv/bin/python ] || uv venv --python 3.10 .venv; } \
     && uv pip install --python .venv/bin/python -r requirements.txt \
     && rm -rf duckdb/build \
     && PATH="$PWD/.venv/bin:$PATH" CXXFLAGS="-include cstdint" sh ./setup.sh ) 2>&1 | tee "$SYA/setup.log" || true
   [ -d "$SYA/benchmarks/ce/parquet-zstd" ] || echo "FAILED: the Shredded Yannakakis data step (see $SYA/setup.log)"
fi

step "6. The kit's prerequisite check"
PAPER_RUN_SYA=$SYA bench/paper_collapsing_telescopes/run/paper-run.sh "$REPO" --check
