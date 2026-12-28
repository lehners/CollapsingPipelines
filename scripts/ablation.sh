#!/usr/bin/env bash
# These flags run without Collapsing; add `k` (benchAll -k) to measure with Collapsing.
set -euo pipefail

# ---------------------------------------------------------------------------
# The paper's ablation (bench/tex/ablation.tex): left-deep flat code as the baseline, then left-deep
# factorized code adding bottom-inserts and then caching with inlining, then bushy plans, then
# parallel execution -- the six curves of the published figure. Each step is one
# bench/scripts/ce.sh run; its output name (bench/results/raw/ce/<mode>_<flags>.txt) is what
# bench/py/plot/ablation.py and the figure read, so the flags must stay spelled exactly as below.
# A step whose output already exists is skipped, so an interrupted run resumes.
#
# Usage:
#   scripts/ablation.sh [warmups] [runs] [-- <extra benchAll args>]
#
# Extra args are appended to every step and become part of the output names (a smoke test with
# `-- -f '^dblp_acyclic_201_0'` therefore never overwrites the real results).
#
# ce.sh runs `git restore factDB/gen`: run this in a worktree, not in a checkout with edited
# generated files.
# ---------------------------------------------------------------------------

cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

WARMUPS="${1:-5}"; [[ $# -gt 0 ]] && shift
RUNS="${1:-10}";   [[ $# -gt 0 ]] && shift

EXTRA=()
if [[ "${1:-}" == "--" ]]; then
    shift
    EXTRA=("$@")
fi

# mode, flags, whether to split the run per dataset (--parts, which also excludes the queries that
# ran out of memory); the bushy steps run without --parts, as the parallel bushy run did in the paper
# (bench/scripts/fact_paper_all.sh).
STEPS=(
    "CodegenFlatLeftDeep       -v     parts"
    "CodegenFactorizedLeftDeep -v     parts"
    "CodegenFactorizedLeftDeep -vb    parts"
    "CodegenFactorizedLeftDeep -vbic  parts"
    "CodegenFactorized         -vbic  whole"
    "CodegenFactorized         -pvbic whole"
)

for step in "${STEPS[@]}"; do
    read -r mode flags split <<< "$step"
    args=("$flags" "${EXTRA[@]}")
    # the name ce.sh gives the output
    out="bench/results/raw/ce/${mode}_$(echo "${args[*]}" | tr -s ' ' '_' | tr -d '-').txt"
    if [[ -f "$out" ]]; then
        echo "==> Skipping $mode $flags: $out exists"
        continue
    fi
    parts=()
    [[ "$split" == parts ]] && parts=(--parts)
    echo "==> $mode ${args[*]}"
    bench/scripts/ce.sh "$mode" "$WARMUPS" "$RUNS" "${parts[@]}" -- "${args[@]}"
done

echo "==> Ablation done. Figure: source venv/bin/activate && make bench/tex/build/ablation.pdf"
