#!/usr/bin/env bash
# Build the generator, generate every query in each flag combination, and check that
# the generated code still compiles.
#
#   scripts/validate-codegen.sh                      # all ce queries, all four modes
#   scripts/validate-codegen.sh -f 'dblp_acyclic_201_0[0-9]'
#   scripts/validate-codegen.sh --run                # also execute and validate result sizes
#   MODES='pvbichk pvbichlk' scripts/validate-codegen.sh
#
# Note this rewrites the tracked byproducts factDB/gen/{QueryHandler.hpp,
# QueryImplementationBenchmark.cpp,queries.txt,query/CMakeLists.txt} -- that is what
# running benchAll does, revert them before committing a generator change.

set -uo pipefail
cd "$(dirname "$0")/.." || exit 1

BUILD=${BUILD:-cmake-build-release}
SCHEMA=${SCHEMA:-ce}
MODES=${MODES:-"pvbick pvbichk pvbichlk v"}   # k: Collapsing (off without it)
FILTER='.*'
RUN=false

while [ $# -gt 0 ]; do
   case "$1" in
      -f|--filter) FILTER=$2; shift 2 ;;
      --run)       RUN=true; shift ;;
      -h|--help)   sed -n '2,15p' "$0"; exit 0 ;;
      *) echo "unknown argument: $1" >&2; exit 2 ;;
   esac
done

BENCH=./$BUILD/benchAll
CMAKELISTS=factDB/gen/query/CMakeLists.txt
EMPTY_LIST=$'set(QUERY_FILES\n   PARENT_SCOPE\n)\n'
failed=0

step() { printf '\n\033[1m== %s\033[0m\n' "$*"; }

# ---------------------------------------------------------------------------------------------------
# 1. Build the generator on its own. The query list is emptied first so that a stale or broken
#    generated file cannot stop benchAll from being relinked -- without this, a failing query TU
#    leaves the old binary in place and the "regeneration" below silently reuses it.
step "building $BENCH (generated queries excluded)"
printf '%s' "$EMPTY_LIST" > $CMAKELISTS
if ! cmake --build "$BUILD" --target benchAll -j"$(nproc)"; then
   echo "generator build FAILED" >&2
   exit 1
fi

# ---------------------------------------------------------------------------------------------------
# 2. Generate. Each run rewrites $CMAKELISTS from the registry in factDB/gen/queries.txt, so after
#    the last mode it lists every query file that should exist.
for flags in $MODES; do
   step "generating -$flags  (filter: $FILTER)"
   if ! $BENCH "$SCHEMA" -f "$FILTER" -m CodegenFactorized -"$flags" -r1 -w0 > /dev/null; then
      echo "generation FAILED for -$flags" >&2
      failed=1
   fi
done

# A query listed in the registry whose .cpp is missing makes cmake fail to configure with a
# confusing "Cannot find source file"; surface it here instead.
missing=0
while read -r path; do
   [ -f "$path" ] || { echo "listed but missing: $path" >&2; missing=$((missing + 1)); }
done < <(grep -oE 'factDB/gen/query/[A-Za-z0-9_]+\.cpp' $CMAKELISTS)
if [ $missing -gt 0 ]; then
   echo "$missing file(s) are registered in factDB/gen/queries.txt but were not generated." >&2
   echo "Re-run without -f, or delete factDB/gen/queries.txt to reset the registry." >&2
   exit 1
fi

count=$(grep -cE 'factDB/gen/query/.*\.cpp' $CMAKELISTS)

# ---------------------------------------------------------------------------------------------------
# 3. Compile the generated code. This is the actual check.
step "compiling $count generated translation units"
cp $CMAKELISTS /tmp/validate-codegen-list.$$
if ! cmake --build "$BUILD" --target benchAll -j"$(nproc)"; then
   echo "generated code FAILED to compile" >&2
   failed=1
fi

# ---------------------------------------------------------------------------------------------------
# 4. Optionally execute. Only meaningful with `v` in the flags, which compiles the result-size
#    check into the generated code -- it has to be set at generation time, not just here.
if [ "$RUN" = true ] && [ $failed -ne 0 ]; then
   echo "skipping execution: the generated code did not compile, benchAll is stale" >&2
elif [ "$RUN" = true ]; then
   for flags in $MODES; do
      step "executing -$flags"
      out=$($BENCH "$SCHEMA" -f "$FILTER" -m CodegenFactorizedPregen -"$flags" 2>&1)
      cp /tmp/validate-codegen-list.$$ $CMAKELISTS   # the run rewrites it again
      bad=$(printf '%s' "$out" | grep -icE 'Assertion|Segmentation|mismatches expected')
      if [ "$bad" -gt 0 ]; then
         printf '%s\n' "$out" | grep -iE 'Assertion|Segmentation|[0-9]+ vs\. [0-9]+' | head -5
         echo "execution FAILED for -$flags" >&2
         failed=1
      else
         echo "ok: $(printf '%s' "$out" | grep -cE '^[0-9]+$') queries validated"
      fi
   done
fi
rm -f /tmp/validate-codegen-list.$$

step "$([ $failed -eq 0 ] && echo 'ALL OK' || echo 'FAILURES -- see above')"
exit $failed
