#!/bin/bash
# measure-memory.sh --flags <flags> --out <dir> [--list <file|sweep-artifact-dir>] [--warmups W] [--runs R]
#                   [--mem 45G] [--exclude <regex>] [--build <dir>] [--mode CodegenFactorized] [--timeout <s>]
#
# Peak memory per query, each query in a process of its own. benchAll's --peakMemory reports the OS peak RSS per
# pipeline part, but ce.sh runs a whole family in one process, and memory that stays resident from earlier queries
# mixes into every later peak. Here every query starts from a fresh process,
# so "rss at start" is the binary plus that query's own tables (loaded before, unloaded after each query).
#
# 1. Generates and registers every query for <flags>, builds benchAll in
#    <build> (default cmake-build-release) and keeps the binary as <out>/benchAll_<flags>; restores factDB/gen.
# 2. Runs each query as `benchAll ce -mCodegenFactorizedPregen -<flags> --peakMemory -f '^<q>$' -w W -r R` inside
#    `systemd-run --user --scope` with MemoryMax=<mem> and no swap, so a query over the cap dies alone (exit 137).
#    After benchAll exits, the scope's cgroup memory.peak (includes page cache) is appended as a cross-check.
# 3. <out>/memory_<flags>.txt: benchAll's output for every query in ce.sh's format (bench/py/parse_raws.py reads it),
#    plus `cgroup memory.peak: N`, `exit: N` and `wall: <s>` (the whole process) per query. <out>/summary_<flags>.tsv: query, exit, peak (median of the
#    runs), rss at start (median, min, max -- max > min means memory stays resident across runs of the same query),
#    cgroup peak.
# --mode: the execution mode to generate (e.g. CodegenFlat, flags without `g`); it runs as <mode>Pregen.
# --mem none: no memory cap (each query still runs in a scope of its own). --schema: benchAll's schema (default ce).
# --timeout: seconds per query process (`timeout -k 5`); a query over it reports `exit: 124`, one over the cap 137.
# A list of at most 200 queries is generated alone (a -f alternation), a longer one as the whole corpus.
# Resumable: a query whose block in memory_<flags>.txt ends with `exit:` is skipped; rerun with the same arguments.
# --list: a file with one query per line, or a scripts/sweep.sh artifact (its PASS queries); default: the worktree's
# sweeps/latest-<none|htv|lazy> for <flags>.
set -u
FLAGS= OUT= LIST= WARMUPS=1 RUNS=3 MEM=45G EXCLUDE= BUILD=cmake-build-release EMODE=CodegenFactorized TIMEOUT=0 SCHEMA=ce
while [ $# -gt 0 ]; do
   case $1 in
      --flags) FLAGS=$2; shift 2 ;;
      --out) OUT=$2; shift 2 ;;
      --list) LIST=$2; shift 2 ;;
      --warmups) WARMUPS=$2; shift 2 ;;
      --runs) RUNS=$2; shift 2 ;;
      --mem) MEM=$2; shift 2 ;;
      --exclude) EXCLUDE=$2; shift 2 ;;
      --build) BUILD=$2; shift 2 ;;
      --mode) EMODE=$2; shift 2 ;;
      --timeout) TIMEOUT=$2; shift 2 ;;
      --schema) SCHEMA=$2; shift 2 ;;
      *) sed -n '2,24p' "$0"; exit 1 ;;
   esac
done
[ -n "$FLAGS" ] && [ -n "$OUT" ] || { sed -n '2,24p' "$0"; exit 1; }
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel) || exit 1
cd "$ROOT" || exit 1
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
case $FLAGS in *l*) MODE=lazy ;; *h*) MODE=htv ;; *) MODE=none ;; esac
[ -n "$LIST" ] || LIST=sweeps/latest-$MODE
QUERIES=$OUT/queries_$FLAGS.txt
if [ -d "$LIST" ]; then
   awk -F'\t' '$2=="PASS"{print $1}' "$LIST/results.tsv" | sed -E 's/^query_CodegenFactorized_[a-z]+_//' > "$QUERIES"
else
   grep -v '^\s*$' "$LIST" > "$QUERIES"
fi
[ -n "$EXCLUDE" ] && { grep -Ev "$EXCLUDE" "$QUERIES" > "$QUERIES.tmp"; mv "$QUERIES.tmp" "$QUERIES"; }
echo "$(wc -l < "$QUERIES") queries for -m$EMODE -$FLAGS (list: $LIST${EXCLUDE:+, excluding $EXCLUDE}), $WARMUPS warmups, $RUNS runs, cap $MEM"

TAG=$FLAGS; [ "$EMODE" = CodegenFactorized ] || TAG=${EMODE}_$FLAGS
QUERIES_TAGGED=$OUT/queries_$TAG.txt; [ "$QUERIES" = "$QUERIES_TAGGED" ] || mv "$QUERIES" "$QUERIES_TAGGED"; QUERIES=$QUERIES_TAGGED
EXE=$OUT/benchAll_$TAG
RAW=$OUT/memory_$TAG.txt
BYPRODUCTS=(factDB/gen/query/CMakeLists.txt factDB/gen/QueryHandler.hpp factDB/gen/QueryImplementationBenchmark.cpp factDB/gen/queries.txt)
if [ ! -x "$EXE" ]; then
   echo "== build $(date '+%F %T')"
   git diff --quiet -- "${BYPRODUCTS[@]}" || { echo "registry byproducts carry edits; refusing to overwrite them"; exit 1; }
   cmake --build "$BUILD" --target benchAll -j"$(nproc)" > "$OUT/build_$TAG.log" 2>&1 || { echo "initial build failed"; exit 1; }
   # The whole corpus, as ce.sh does, unless the list is short: a -f alternation over thousands of names is no
   # std::regex workload.
   GENFILTER=()
   [ "$(wc -l < "$QUERIES")" -le 200 ] && GENFILTER=(-f "^($(paste -sd'|' "$QUERIES"))\$")
   "$BUILD/benchAll" "$SCHEMA" -m "$EMODE" -"$FLAGS" "${GENFILTER[@]}" -r1 -w0 > "$OUT/generate_$TAG.log" 2>&1 || { echo "generation failed, see $OUT/generate_$TAG.log"; git checkout -- "${BYPRODUCTS[@]}"; exit 1; }
   cmake --build "$BUILD" --target benchAll -j"$(nproc)" >> "$OUT/build_$TAG.log" 2>&1 || { echo "build failed, see $OUT/build_$TAG.log"; git checkout -- "${BYPRODUCTS[@]}"; exit 1; }
   cp "$BUILD/benchAll" "$EXE"
   git checkout -- factDB/gen
   git -C "$ROOT" rev-parse HEAD > "$OUT/commit_$TAG.txt"; git -C "$ROOT" diff --stat >> "$OUT/commit_$TAG.txt"
fi

INNER=$OUT/inner.sh
cat > "$INNER" <<'INNER_EOF'
#!/bin/bash
# exe flags query warmups runs mode timeout schema: one query, then the scope's cgroup peak and the exit code.
if [ "$7" != 0 ]; then
   timeout -k 5 "$7" "$1" "$8" -m"$6"Pregen -"$2" --peakMemory -f "^$3\$" -w "$4" -r "$5" 2>&1
else
   "$1" "$8" -m"$6"Pregen -"$2" --peakMemory -f "^$3\$" -w "$4" -r "$5" 2>&1
fi
rc=$?
echo "cgroup memory.peak: $(cat /sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)/memory.peak 2>/dev/null)"
echo "exit: $rc"
INNER_EOF
# --mem none: no cap; the query still runs in a scope of its own, so an out-of-memory kill
# stops that scope only.
if [ "$MEM" = none ]; then CAPARGS=; else CAPARGS="-p MemoryMax=$MEM -p MemorySwapMax=0"; fi
echo "== run $(date '+%F %T')"
touch "$RAW"
done_queries() { awk '/^queryname: /{q=$2} /^exit: /{print q}' "$RAW"; }
n=0; total=$(wc -l < "$QUERIES")
while read -r q; do
   n=$((n + 1))
   grep -qxF "$q" <(done_queries) && continue
   t0=$(date +%s.%N)
   # Everything inside the scope: benchAll, then the cgroup's own peak; the scope ends when bash does.
   # The inner command lives in a file: systemd-run substitutes ${...} in its own arguments.
   systemd-run --user --scope -q $CAPARGS \
      bash "$INNER" "$EXE" "$FLAGS" "$q" "$WARMUPS" "$RUNS" "$EMODE" "$TIMEOUT" "$SCHEMA" > "$OUT/current.txt" 2>&1
   # A query killed by the cap never prints its queryname line from inside: add one so the block is attributed.
   grep -q "^queryname: $q\$" "$OUT/current.txt" || sed -i "1i queryname: $q" "$OUT/current.txt"
   grep -q '^exit: ' "$OUT/current.txt" || echo "exit: killed" >> "$OUT/current.txt"
   echo "wall: $(echo "$(date +%s.%N) - $t0" | bc)" >> "$OUT/current.txt"
   cat "$OUT/current.txt" >> "$RAW"
   [ $((n % 100)) -eq 0 ] && echo "   $n / $total $(date '+%T')"
done < "$QUERIES"
rm -f "$OUT/current.txt"
# Every benchAll run, a Pregen one too, rewrites QueryHandler.hpp/QueryImplementationBenchmark.cpp in its tree, and
# generation overwrites the tracked query files (query_CodegenFactorized_picb_*): restore all of factDB/gen, as ce.sh.
git checkout -- factDB/gen

awk 'function med(s){match(s,/[0-9.]+ median/); return substr(s,RSTART,RLENGTH-7)}
     function fld(s,k){match(s,"[0-9.]+ " k); return substr(s,RSTART,RLENGTH-length(k)-1)}
     BEGIN{print "query\texit\tpeak\trss_start\trss_start_min\trss_start_max\tcgroup_peak"}
     /^queryname: /{q=$2; p=s=smin=smax=c=""}
     / \[byte\] peak memory:/{p=med($0)}
     / \[byte\] rss at start:/{s=med($0); smin=fld($0,"min"); smax=fld($0,"max")}
     /^cgroup memory.peak:/{c=$3}
     /^exit: /{print q "\t" $2 "\t" p "\t" s "\t" smin "\t" smax "\t" c}' "$RAW" > "$OUT/summary_$TAG.tsv"
echo "== done $(date '+%F %T'): $(($(wc -l < "$OUT/summary_$TAG.tsv") - 1)) queries; exit != 0: $(awk -F'\t' 'NR>1 && $2!="0"' "$OUT/summary_$TAG.tsv" | wc -l)"
