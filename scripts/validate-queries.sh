#!/bin/bash
# validate-queries.sh [--chunk N] <flags> <query-list-file|sweep-artifact-dir> <out-file> [repeats]
# validate-queries.sh --selftest <flags> [query] [repeats]
#   flags: e.g. pvbickg (NONE), pvbichkg (HTV) or pvbichlkg (LAZY) -- the same flags the sweeps generate with
#   (k: Collapsing, off without it).
#   list:  a file with one query name per line, or a scripts/sweep.sh artifact directory: then every query whose
#          verdict in its results.tsv is PASS (NOPLAN, REFUSED, CRASH and FAIL have nothing to run).
#   --chunk N: generate, register, build and run N queries at a time (default: all at once). Bounds the build --
#          one build over the whole corpus is impractical -- and keeps a crash or OOM local to its chunk.
#   env:   BUILD (default cmake-build-release), ROOT (default: the repo this script lives in; set it to a
#          worktree to validate that tree's generator, e.g. a "before" state), MEM (e.g. 40G: each run executes in a
#          `systemd-run --user --scope` with that MemoryMax and no swap; two NONE queries exceed 40 GB), MODE (default
#          CodegenFactorized; CodegenFlat for the Flat reference): generated with -m MODE, run with -m MODEPregen, KEEP
#          (a file each query's full run output is appended to, e.g. the `treesize` lines of a -t run).
# Resumable: a query that already has a line in <out-file> is skipped, so an interrupted run continues where it
# stopped when started again with the same arguments.
# A query whose generation throws (a refused shape) or crashes gets "<q> refused <message>" / "<q> genfail exit <rc>"
# instead of ending the run: generation continues without it, as scripts/sweep.sh does.
# Regenerates AND registers the listed queries, builds, then runs each one <repeats> times under
# CodegenFactorizedPregen and reports per query: ran=N/N crashes= mismatches= [<got> vs. <expected>].
# The repeats run in ONE process (benchAll -r N), so the relations load once per query, not once per run;
# every run is still checked (the result-size check is inside the generated query()).
# Why the ran= counter: benchAll rewrites four tracked byproduct files (factDB/gen/query/CMakeLists.txt,
# QueryHandler.hpp, QueryImplementationBenchmark.cpp, queries.txt); reverting them un-registers queries, and a
# query that never runs would otherwise read as a clean pass. ran must be N/N. It counts the runs that
# reached a result: each run prints its count on a line of its own after "run    query", before the check.
# A mismatch aborts the query ("Result size mismatches expected result size.", exit 134): counted as a
# mismatch, not a crash. A mismatch or crash ends the process, so the remaining runs do not execute:
# crashes/mismatches are then 1/N and the line says "aborted in run K". The byproducts are restored at the end.
# "nocheck" at the end of a line: the query's generated file has no result-size check, so ran=N/N proves
# nothing about its result. A query without a cached plan (1-byte file) shows ran=0/N instead.
# Under the output sink (flag o) each run also prints "checksum <hex>": the line then ends in checksum=<hex>, or in
# every distinct value comma-separated if the runs disagree. Compare it across modes against the Flat (MODE=CodegenFlat)
# run of the same query; the script itself checks only the count.
# --selftest proves the script catches a wrong result, on one query (default dblp_acyclic_201_01, 2 repeats):
# the query must validate clean, then fail as "mismatches=1/N ... aborted in run 1" once its expected count is
# patched to expected+1 in the generated .cpp; the file is restored and rebuilt afterwards. Prints
# SELFTEST_PASS (exit 0) or SELFTEST_FAIL (exit 1). It uses the same per-query check as a normal run.
# Loading is fast only with the binary <csv>.tbl cache next to bench/data/ce/*.csv (build and run the
# genTblFromCSV target once); without it every relation is parsed from CSV.
cd "${ROOT:-$(cd "$(dirname "$0")/.." && pwd)}"
BUILD=${BUILD:-cmake-build-release}
MODE=${MODE:-CodegenFactorized}
REGISTRY=(factDB/gen/query/CMakeLists.txt factDB/gen/QueryHandler.hpp factDB/gen/QueryImplementationBenchmark.cpp factDB/gen/queries.txt)
# The two tracked query files the registry always lists; generate_and_build regenerates them so they compile.
REGISTERED=(factDB/gen/query/query_CodegenFactorized_picb_dblp_acyclic_201_00.cpp factDB/gen/query/query_CodegenFlat_picb_dblp_acyclic_201_00.cpp)

reset_registry() { git checkout -- "${REGISTRY[@]}"; }
# At the very end only: restoring them before a build would leave the registry listing files of the other flags.
restore_registered() { git checkout -- "${REGISTERED[@]}"; }

# generate_queries <flags> <list-file> <out-file>: generates the listed queries, one benchAll pass; a query whose
# generation fails is reported to <out-file> and excluded, and the pass repeats without it (scripts/sweep.sh's step 1).
generate_queries() {
  local re excluded="" rc q msg log
  log=$(mktemp)
  while :; do
    re="^($(paste -sd'|' "$2"))\$"
    [ -n "$excluded" ] && re="(?!($excluded)\$)$re"
    # In a subshell: an expected abort would otherwise make bash print "Aborted (core dumped)".
    (./$BUILD/benchAll ce -f "$re" -m $MODE -$1 > "$log" 2>&1) 2>/dev/null; rc=$?
    [ $rc -eq 0 ] && break
    q=$(awk '/^queryname: /{q=$2; skipped=0} / skipped, not matching regex$/{skipped=1} END{if (!skipped) print q}' "$log")
    [ -n "$q" ] || { echo "GENERATE_FAILED outside any query (exit $rc)"; tail -5 "$log"; rm -f "$log"; return 1; }
    msg=$(grep -m1 -o 'what():.*' "$log" | sed -E 's/^what\(\): *//' | cut -c1-200)
    if [ -n "$msg" ]; then echo "$q refused $msg" >> "$3"; else echo "$q genfail exit $rc" >> "$3"; fi
    excluded="${excluded:+$excluded|}$q"
    grep -vx "$q" "$2" > "$2.tmp"; mv "$2.tmp" "$2"
    [ -s "$2" ] || break
  done
  rm -f "$log"
}

# generate_and_build <flags> <regex> <build-log>
generate_and_build() {
  # The two tracked query files the checked-out registry always lists, regenerated so they compile. They go first:
  # -picb and -pvbicg write the same file name, so they must not overwrite a listed 201_00.
  ./$BUILD/benchAll ce -f "^dblp_acyclic_201_00$" -m CodegenFactorized -picb >/dev/null 2>&1
  ./$BUILD/benchAll ce -f "^dblp_acyclic_201_00$" -m CodegenFlat -picb >/dev/null 2>&1
  ./$BUILD/benchAll ce -f "$2" -m $MODE -$1 >/dev/null 2>&1 || { echo GENERATE_FAILED; return 1; }
  cmake --build $BUILD --target benchAll -j$(nproc) > "$3" 2>&1 || { echo BUILD_FAILED; grep -m5 ' error' "$3"; return 1; }
}

# file_flags <flags>: the flags in a generated file's name, in genModeString's order (scripts/sweep.sh: FILEFLAGS)
file_flags() { printf '%s\n' npicbhlotku | fold -w1 | while read -r c; do case "$1" in *"$c"*) printf '%s' "$c" ;; esac; done; }
# query_file <flags> <query>: the generated file the registry lists for it under these flags. Not the first match: the
# registry always lists the tracked picb file for dblp_acyclic_201_00 too.
query_file() { grep -oE "factDB/gen/query/query_${MODE}_$(file_flags "$1")_$2\.cpp" factDB/gen/query/CMakeLists.txt | head -1; }

# check_query <flags> <query> <repeats>: prints the query's result line
check_query() {
  local q=$2 n=$3 crash=0 mism=0 res="" o rc ran f cs
  local run=(timeout $((600*n)) ./$BUILD/benchAll ce -f "^$q\$" -m ${MODE}Pregen -$1 -r $n)
  [ -n "$MEM" ] && run=(systemd-run --user --scope --quiet -p MemoryMax=$MEM -p MemorySwapMax=0 "${run[@]}")
  o=$("${run[@]}" 2>&1); rc=$?
  [ -n "$KEEP" ] && echo "$o" >> "$KEEP"
  ran=$(echo "$o" | sed -n '/^run    query/,$p' | grep -cE '^[0-9]+$')
  echo "$o" | grep -q "queryname: $q" || ran=0
  if echo "$o" | grep -q "mismatches expected"; then
    mism=1; res="$(echo "$o"|grep -oE '[0-9]+ vs\. [0-9]+'|tail -1) aborted in run $ran"   # uncaught throw: not a crash
  elif [ $rc -ne 0 ] || echo "$o" | grep -qE "SEGV|Assertion|Invalid subscript|terminate called"; then
    crash=1; res="aborted in run $((ran+1))"; [ $rc -eq 124 ] && res="timeout in run $((ran+1))"
  fi
  f=$(query_file "$1" "$q")
  if [ -n "$f" ] && [ "$(stat -c%s "$f" 2>/dev/null || echo 0)" -gt 1 ] && ! grep -qE 'if \(counter[0-9]+ != [0-9]+\)' "$f"; then
    res="${res:+$res }nocheck"
  fi
  cs=$(echo "$o" | sed -n 's/^checksum \([0-9a-f]*\)$/\1/p' | sort -u | paste -sd,)
  [ -n "$cs" ] && res="${res:+$res }checksum=$cs"
  echo "$q ran=$ran/$n crashes=$crash/$n mismatches=$mism/$n $res"
}

selftest() {
  local flags=$1 q=${2:-dblp_acyclic_201_01} n=${3:-2} log f exp bad pos neg ok=1
  log=$(mktemp); reset_registry
  generate_and_build "$flags" "^$q\$" "$log" || { echo SELFTEST_FAIL; reset_registry; return 1; }
  f=$(query_file "$flags" "$q")
  if [ -z "$f" ] || [ "$(grep -cE 'if \(counter[0-9]+ != [0-9]+\)' "$f")" -ne 1 ]; then
    echo "no single result-size check in '$f'"; echo SELFTEST_FAIL; reset_registry; return 1
  fi
  exp=$(grep -oE 'if \(counter[0-9]+ != [0-9]+\)' "$f" | grep -oE '[0-9]+\)$' | tr -d ')'); bad=$((exp + 1))
  pos=$(check_query "$flags" "$q" "$n"); echo "positive: $pos"
  [[ "${pos% checksum=*}" =~ ^$q\ ran=$n/$n\ crashes=0/$n\ mismatches=0/$n\ *$ ]] || ok=0
  cp "$f" "$f.selftest-orig"
  sed -i -E "s/(if \(counter[0-9]+ != )$exp\)/\1$bad)/; s/(<< \" vs\. \" << )$exp /\1$bad /" "$f"
  if cmake --build $BUILD --target benchAll -j$(nproc) > "$log" 2>&1; then
    neg=$(check_query "$flags" "$q" "$n"); echo "negative (expected count patched to $bad): $neg"
    [[ "${neg% checksum=*}" == "$q ran=1/$n crashes=0/$n mismatches=1/$n $exp vs. $bad aborted in run 1" ]] || ok=0
  else
    echo "negative: BUILD_FAILED"; ok=0
  fi
  mv "$f.selftest-orig" "$f"; touch "$f"   # newer than its patched object, so the next build recompiles it
  cmake --build $BUILD --target benchAll -j$(nproc) > "$log" 2>&1 || { echo "restore: BUILD_FAILED"; ok=0; }
  reset_registry; restore_registered; rm -f "$log"
  [ $ok -eq 1 ] && { echo SELFTEST_PASS; return 0; }
  echo SELFTEST_FAIL; return 1
}

if [ "$1" = "--selftest" ]; then shift; selftest "$@"; exit $?; fi

CHUNK=0
if [ "$1" = "--chunk" ]; then CHUNK=$2; shift 2; fi
FLAGS=$1; QS=$2; OUT=$3; N=${4:-3}
ALL=$(mktemp)
if [ -d "$QS" ]; then
  [ -f "$QS/results.tsv" ] || { echo "$QS has no results.tsv"; exit 1; }
  # Rows are named like the generated files: query_<mode>_<fileflags>_<name>.
  awk -F'\t' 'NR > 1 && $2 == "PASS" { sub(/^query_[A-Za-z]+_[a-z]+_/, "", $1); print $1 }' "$QS/results.tsv" > "$ALL"
else
  grep -v '^$' "$QS" > "$ALL"
fi
touch "$OUT"
# Resume: drop the queries the output already has a line for.
# FILENAME, not NR == FNR: with an empty <out-file> (a fresh run) NR == FNR would hold on the list too and drop it all.
awk -v O="$OUT" 'FILENAME == O { done[$1] = 1; next } !($1 in done)' "$OUT" "$ALL" > "$ALL.todo"
TOTAL=$(wc -l < "$ALL"); TODO=$(wc -l < "$ALL.todo")
echo "validating $TODO of $TOTAL queries ($((TOTAL - TODO)) already in $OUT)"
[ "$CHUNK" -gt 0 ] || CHUNK=$TODO
split -l "$CHUNK" -d -a 4 "$ALL.todo" "$ALL.chunk."
for c in "$ALL".chunk.*; do
  [ -s "$c" ] || continue
  reset_registry
  generate_queries "$FLAGS" "$c" "$OUT" || { reset_registry; exit 1; }
  if [ -s "$c" ]; then
    generate_and_build "$FLAGS" "^($(paste -sd'|' "$c"))\$" "$OUT.build.log" || { reset_registry; exit 1; }
    while read -r q; do
      [ -z "$q" ] && continue
      check_query "$FLAGS" "$q" "$N" >> "$OUT"
    done < "$c"
  fi
  echo "chunk $(basename "$c"): $(wc -l < "$OUT") of $TOTAL done"
done
rm -f "$ALL" "$ALL".todo "$ALL".chunk.*
reset_registry
restore_registered
echo VALIDATE_DONE
