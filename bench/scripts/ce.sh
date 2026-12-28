#!/usr/bin/env bash
# Flags without `k` run without Collapsing; add `k` (benchAll -k) to measure with Collapsing.
set -euo pipefail

# ---------------------------------------------------------------------------
# Usage:
#   bench/scripts/ce.sh <mode> [warmups] [runs] [-- <extra args>]
#   bench/scripts/ce.sh <mode> [warmups] [runs] --parts [-- <extra args>]
#
# Examples:
#   bench/scripts/ce.sh CodegenFactorized 5 10 -- -pvbic
#   bench/scripts/ce.sh CodegenFactorized 5 10 --parts -- -pvbic
# ---------------------------------------------------------------------------

cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

BUILD_DIR="build"
GEN_DIR="factDB/gen"

usage() {
    echo "Usage: $0 <mode> [warmups] [runs] [--parts] [-- <extra args>]"
    exit 1
}

# --- parse args -------------------------------------------------------------
[[ $# -lt 1 ]] && usage

MODE="$1"; shift
WARMUPS="${1:-5}";  [[ $# -gt 0 ]] && shift
RUNS="${1:-10}";    [[ $# -gt 0 ]] && shift

PARTS=false
if [[ "${1:-}" == "--parts" ]]; then
    PARTS=true
    shift
fi

EXTRA=()
if [[ "${1:-}" == "--" ]]; then
    shift
    EXTRA=("$@")
fi

# --- output files -----------------------------------------------------------
OUT_DIR="bench/results/raw/ce"
mkdir -p "$OUT_DIR"

if [[ ${#EXTRA[@]} -gt 0 ]]; then
    EXTRA_SUFFIX="_$(echo "${EXTRA[*]}" | tr -s ' ' '_' | tr -d '-')"
else
    EXTRA_SUFFIX=""
fi

BASE_NAME="${OUT_DIR}/${MODE}${EXTRA_SUFFIX}"

OUT_FILE="${BASE_NAME}.txt"
if [[ -f "$OUT_FILE" ]]; then
    echo "Error: output file '$OUT_FILE' already exists. Remove it to re-run."
    exit 1
fi

# --- helpers ----------------------------------------------------------------
restore_gen() {
    echo "==> Restoring $GEN_DIR"
    git restore "$GEN_DIR"
}

build_bench() {
    # CMakeLists.txt refuses a Makefiles build when ninja is installed; an existing build dir keeps its generator.
    if [[ -f CMakeCache.txt ]]; then
        cmake -DCMAKE_BUILD_TYPE=Release ..
    else
        cmake -G Ninja -DCMAKE_BUILD_TYPE=Release ..
    fi
    cmake --build . --target benchAll -j"$(nproc)"
}

# --- initial build ----------------------------------------------------------
restore_gen
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

echo "==> Initial build"
build_bench

# --- codegen + compile ------------------------------------------------------
EXE="${BUILD_DIR}/benchAll_${MODE}"

echo "==> Generating query files: -m${MODE}"
./benchAll ce -m"${MODE}" -r1 -w0 "${EXTRA[@]}"
echo "==> Rebuilding"
build_bench
cd ..
mv "${BUILD_DIR}/benchAll" "$EXE"
echo "==> Saved executable: $EXE"
restore_gen
cd "$BUILD_DIR"

# --- run --------------------------------------------------------------------
echo "==> Running: -m${MODE}Pregen -> $OUT_FILE"
cd ..

if [[ "$PARTS" == true ]]; then
  echo "Run dblp part 1"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" "-f^dblp_acyclic_2(?:0[1-9]|1[0-6])" -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.dblp1.txt"
  echo "Run dblp part 2"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" "-f^dblp(?!_acyclic_2(?:0[1-9]|1[0-6])).*" -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.dblp2.txt"
  echo "Run epinions"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -f^epinions.* -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.epinions.txt"
  echo "Run hetio"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -f^hetio.* -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.hetio.txt"
  echo "Run job"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -f^job.* -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.job.txt"
  echo "Run watdiv"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -f^watdiv.* -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.watdiv.txt"
  echo "Run yago"
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -f^yago.* -r"${RUNS}" "${EXTRA[@]}" &> "$BASE_NAME.yago.txt"

  echo "unify parts into $OUT_FILE"
  cat "$BASE_NAME".{dblp1,dblp2,epinions,hetio,job,watdiv,yago}.txt > "$OUT_FILE"
else
  "$EXE" ce -m"${MODE}Pregen" -w"${WARMUPS}" -r"${RUNS}" "${EXTRA[@]}" &> "$OUT_FILE"
fi

echo "==> Done. Results written to $OUT_FILE"
