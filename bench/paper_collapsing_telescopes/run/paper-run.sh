#!/bin/bash
# paper-run.sh <repo> [--check] [--from <phase>] [--only <phase>] [--out <dir>] [--dry-run] [--micro "<steps>"]
#
# The paper run of "Collapsing Telescopes": every experiment of the paper, back to back on one machine, from one commit.
# Every number, table and figure input of the paper's evaluation comes from this run (see ../README.md).
# <repo>: a clean checkout (worktree) of the commit to measure, with bench/data and factDB/gen/estimates.db in place
# (../setup.sh). Nothing outside <repo> is written, except by phase sya (in the Shredded Yannakakis checkout).
#
# Rules: no memory cap per query; one 30 min limit per query for every system (all warmups and runs of the query
# together); an out-of-memory kill, timeout, crash or result mismatch is recorded once and never retried; timing and
# memory are separate passes; DuckDB 2.0.0 without spilling; estimates.db is used as it is (sha256 recorded); one
# compiler for every build dir (PAPER_RUN_CXX, default g++-15; --check refuses a build dir configured with another one).
#
# Variants (flags: c count caching, k Collapsing, o full output, u unchained table):
#   F Flat; E Eager, IV Index Views, T Telescoping (without Collapsing); TC Telescoping + Collapsing; EC, IVC Eager /
#   Index Views + Collapsing; TCnc TC without count caching; Enc IVnc Tnc E / IV / T without count caching (the
#   ladder without caching); Fo Eo IVo To TCo full output; Tu Fu (count) and IVou Tou (full output) on the unchained
#   table. EC and IVC differ from E and IV only on queries with a bottom insert, so they are generated (and run) for the
#   bottom-insert queries only (lists/bottom-insert.txt, from TC's query-stats).
#
# Phases (each resumable; a finished phase leaves <out>/<phase>.done and is skipped):
#   0 check      prerequisites only (also: --check)
#   1 build      one benchAll per variant (TC F E IV T EC IVC TCnc Enc IVnc Tnc Fo Eo IVo To TCo), active-query
#                lists, DuckDB venv, Umbra database
#   2 count      CE count(*): timing (5 warmups, 10 runs) of F E IV T TC EC IVC, DuckDB, Umbra in three configurations
#                (none, official = L&E, denseht); then memory (one process per query, 0 warmups, 1 run, --peakMemory)
#                of F E IV T TC EC IVC (no DuckDB/Umbra memory)
#   3 output     CE -o (every result tuple into a count and checksum): timing of Fo Eo IVo To TCo; memory of Fo and TCo
#                (the other factorized -o memories equal their count memory)
#   4 nocache    TCnc Enc IVnc Tnc timing (all count caching off)
#   5 ucount     the unchained table (`u`), timing only: count(*) of Tu Fu, full output (-o) of IVou Tou; their
#                chaining arms are T F / IVo To of phases count and output. No Collapsing: UnchainedHashTable has no
#                finalizeGrouped.
#   6 micro      chainsUniform (bench/scripts/chains.sh), count(*), F E IV T EC IVC TC, |S| = 4,032,000, MICRO_UNIFORM_MEM
#                as cap (--micro "sweeps" adds the older chain sweeps, not part of the paper)
#   7 ssb        SSB SF10 (dry run: SF1): F E IV T TC timing + memory, Umbra timing in two configurations
#                (none = "Umbra", official = "Umbra L&E"), each with a count check
#   8 sya        Shredded Yannakakis on CE: the authors' experiments/ce/run.sh (10 repetitions per plan, both plans) in
#                the checkout PAPER_RUN_SYA (default external/sya, commit SYA_COMMIT; ../setup.sh prepares it). Single-
#                threaded, ~4 h. Not in a dry run.
#   9 summary    per system: queries run / timed out / killed / mismatched, and meta.json per phase
#
# --dry-run: a few queries per family, 0 warmups and 1 run, PAPER_RUN_MEM (default 16G) as a cap on every benchAll
#   process and DuckDB/Umbra container, so the whole script can be tried on a workstation. Writes to <out>-dry.
# Results: <out> (default <repo>/sweeps/paper-run-<sha>/). progress.log there says where the run is.
set -u
REPO=
FROM=0 ONLY= CHECK=false DRY=false OUTDIR= MICRO_STEPS="uniform"
while [ $# -gt 0 ]; do
   case $1 in
      --check) CHECK=true; shift ;;
      --from) FROM=$2; shift 2 ;;
      --only) ONLY=$2; shift 2 ;;
      --out) OUTDIR=$2; shift 2 ;;
      --dry-run) DRY=true; shift ;;
      --micro) MICRO_STEPS=$2; shift 2 ;;
      -h|--help) sed -n '2,45p' "$0"; exit 0 ;;
      *) [ -z "$REPO" ] && { REPO=$1; shift; continue; }; echo "unknown argument $1"; exit 2 ;;
   esac
done
[ -n "$REPO" ] || { sed -n '2,45p' "$0"; exit 2; }
for step in ${MICRO_STEPS//,/ }; do
   case $step in sweeps|uniform) ;; *) echo "unknown --micro step $step (sweeps, uniform)"; exit 2 ;; esac
done
REPO=$(cd "$REPO" && pwd) || exit 1
cd "$REPO" || exit 1
KIT=$REPO/bench/paper_collapsing_telescopes/run
SHA=$(git rev-parse --short HEAD)
OUT=${OUTDIR:-$REPO/sweeps/paper-run-$SHA}
$DRY && OUT=$OUT-dry
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
J=${PAPER_RUN_JOBS:-$(nproc)}   # PAPER_RUN_JOBS: fewer build jobs (dry runs next to other work)
TIMEOUT=1800
WARMUPS=5 RUNS=10
BUILD=$REPO/cmake-build-release
CXX_BIN=${PAPER_RUN_CXX:-g++-15}   # the one compiler of every build dir
CC_BIN=${PAPER_RUN_CC:-${CXX_BIN/g++/gcc}}
UMBRA_IMAGE=umbra-release:7be3269b0
DUCKDB_VERSION=2.0.0
# Shredded Yannakakis: the authors' reproducibility repository (UHasselt-DSI-Data-Systems-Lab/
# code-reproducability-yannakakis-vldb2025) at this commit, prepared by ../setup.sh
SYA=${PAPER_RUN_SYA:-$REPO/external/sya}
SYA_COMMIT=2d75c9670cd693378dc5f4fc72edc359dd4bb6d1
if $DRY; then
   WARMUPS=0 RUNS=1
   export PAPER_RUN_MEM=${PAPER_RUN_MEM:-16G}
   DOCKER_MEM=(--docker-memory "${PAPER_RUN_MEM,,}")
   # two queries per family, the same ones for every system
   DRYLIST=$OUT/dry-queries.txt
else
   DOCKER_MEM=()
fi
BYPRODUCTS=(factDB/gen/query/CMakeLists.txt factDB/gen/QueryHandler.hpp factDB/gen/QueryImplementationBenchmark.cpp factDB/gen/queries.txt)

# Variants: tag, execution mode, flags. The tag names binaries, lists and outputs (see the header).
declare -A VMODE VFLAGS
v() { VMODE[$1]=$2; VFLAGS[$1]=$3; }
v F    CodegenFlat       pvbic
v E    CodegenFactorized pvbicg
v IV   CodegenFactorized pvbichg
v T    CodegenFactorized pvbichlg
v TC   CodegenFactorized pvbichlkg
v EC   CodegenFactorized pvbickg
v IVC  CodegenFactorized pvbichkg
v TCnc CodegenFactorized pvbihlkg
v Enc  CodegenFactorized pvbig
v IVnc CodegenFactorized pvbihg
v Tnc  CodegenFactorized pvbihlg
v Fo   CodegenFlat       pvbio
v Eo   CodegenFactorized pvbiog
v IVo  CodegenFactorized pvbihog
v To   CodegenFactorized pvbihlog
v TCo  CodegenFactorized pvbihlkog
v IVou CodegenFactorized pvbihoug
v Tou  CodegenFactorized pvbihloug
v Tu   CodegenFactorized pvbichlug
v Fu   CodegenFlat       pvbicu
COUNT_VARIANTS=(F E IV T TC)       # whole corpus
BI_VARIANTS=(EC IVC)               # bottom-insert queries only
OUTPUT_VARIANTS=(Fo Eo IVo To TCo)
NOCACHE_VARIANTS=(TCnc Tnc IVnc Enc)
UCOUNT_VARIANTS=(Tu Fu IVou Tou)   # timing only
UMBRA_CE_CONFIGS=(none official denseht)   # ce_umbra_le.py --le-config; result files umbra_le, umbra_le_<config>
# Generated (and run) for the bottom-insert queries only.
bi_only() { case " ${BI_VARIANTS[*]} " in *" $1 "*) return 0 ;; esac; return 1; }
# ce.sh --parts: one process per family (dblp in two halves)
FAMILIES=(
   "dblp1 ^dblp_acyclic_2(?:0[1-9]|1[0-6])"
   "dblp2 ^dblp(?!_acyclic_2(?:0[1-9]|1[0-6])).*"
   "epinions ^epinions.*"
   "hetio ^hetio.*"
   "job ^job.*"
   "watdiv ^watdiv.*"
   "yago ^yago.*"
)

log() { echo "== $* $(date '+%F %T') load $(cut -d' ' -f1-3 /proc/loadavg) mem_avail $(awk '/MemAvailable/{printf "%.1fG", $2/1048576}' /proc/meminfo)" | tee -a "$OUT/progress.log"; }
die() { restore; log "FAILED: $*"; exit 1; }
restore() { git checkout -q -- factDB/gen; }
# The letters in KnownQueries::genModeString's order.
file_flags() { printf '%s\n' npicbhlotku | fold -w1 | while read -r c; do case "$1" in *"$c"*) printf '%s' "$c" ;; esac; done; }
exe() { echo "$OUT/bin/benchAll_$1"; }
list() { echo "$OUT/lists/$1.txt"; }

# The C++ compiler a build dir was configured with (empty if not configured).
build_compiler() { sed -n 's/^CMAKE_CXX_COMPILER:[A-Z]*=//p' "$1/CMakeCache.txt" 2>/dev/null; }

# meta.json of a phase: what ran, where, from what
meta() {
   local phase=$1; shift
   {
      echo "{"
      echo "  \"phase\": \"$phase\", \"date_utc\": \"$(date -u +%FT%TZ)\", \"dry_run\": $DRY,"
      echo "  \"commit\": \"$(git rev-parse HEAD)\", \"tracked_changes\": \"$(git status --short --untracked-files=no | tr '\n' ' ')\","
      echo "  \"host\": \"$(hostname)\", \"cpu\": \"$(lscpu | sed -n 's/^Model name: *//p' | head -1)\", \"threads\": $J,"
      echo "  \"ram_gib\": $(awk '/MemTotal/{printf "%d", $2/1048576}' /proc/meminfo), \"kernel\": \"$(uname -r)\","
      echo "  \"timeout_s\": $TIMEOUT, \"warmups\": $WARMUPS, \"runs\": $RUNS, \"memory_cap\": \"${PAPER_RUN_MEM:-none}\","
      echo "  \"estimates_db_sha256\": \"$(sha256sum factDB/gen/estimates.db | cut -c1-64)\","
      echo "  \"compiler\": \"$(build_compiler "$BUILD") ($("$(build_compiler "$BUILD")" --version 2>/dev/null | head -1))\","
      [ -n "${META_EXTRA:-}" ] && echo "  $META_EXTRA,"
      echo "  \"duckdb\": \"$DUCKDB_VERSION\", \"umbra_le_image\": \"$UMBRA_IMAGE $(docker image inspect "$UMBRA_IMAGE" --format '{{.Id}}' 2>/dev/null)\","
      echo "  \"binaries\": {"
      local first=true
      local t b
      for t in "$@"; do
         [ -x "$(exe "$t")" ] || continue
         b=${t#ssb_sf*-}
         $first || echo ","; first=false
         printf '    "%s": {"mode": "%s", "flags": "%s", "sha256": "%s"}' "$t" "${VMODE[$b]}" "${VFLAGS[$b]}" "$(sha256sum "$(exe "$t")" | cut -c1-64)"
      done
      echo; echo "  }"
      echo "}"
   } > "$OUT/meta-$phase.json"
}

# ---------------------------------------------------------------------------------------------------
phase_check() {
   local bad=0
   fail() { echo "MISSING: $*"; bad=1; }
   [ -z "$(git status --short --untracked-files=no)" ] || { $DRY && echo "NOTE (dry run): tracked files modified" || fail "a clean tree (tracked files modified: $(git status --short --untracked-files=no | tr '\n' ' '))"; }
   [ -s factDB/gen/estimates.db ] || fail "factDB/gen/estimates.db (cached plans: bench/paper_collapsing_telescopes/download.sh plans)"
   [ -s bench/data/ce/dblp1.csv ] || fail "bench/data/ce/*.csv (bench/ce/setup.sh)"
   $DRY || [ -s bench/data/ssb/sf10/lineorder.tbl ] || fail "bench/data/ssb/sf10 (bench/ssb/setup.sh 10)"
   ls bench/data/ce/*.csv.tbl > /dev/null 2>&1 || echo "NOTE: no bench/data/ce/*.csv.tbl load cache (built in phase 1: genTblFromCSV)"
   systemd-run --user --scope -q true 2>/dev/null || fail "systemd-run --user --scope (over ssh: sudo loginctl enable-linger $USER, log in again)"
   for t in cmake ninja git awk bc python3 docker lscpu; do command -v $t > /dev/null || fail "command $t"; done
   command -v "$CXX_BIN" > /dev/null && command -v "$CC_BIN" > /dev/null || fail "compilers $CXX_BIN / $CC_BIN (PAPER_RUN_CXX, PAPER_RUN_CC)"
   local cxx; cxx=$(build_compiler "$BUILD")
   [ -z "$cxx" ] || [ "$(readlink -f "$cxx")" = "$(readlink -f "$(command -v "$CXX_BIN")")" ] \
      || fail "$BUILD is configured with $cxx, not $CXX_BIN: remove the build dir (one compiler for every run)"
   docker image inspect "$UMBRA_IMAGE" > /dev/null 2>&1 || fail "docker image $UMBRA_IMAGE (Umbra LE)"
   python3 -c 'import venv, ensurepip' 2>/dev/null || fail "python3 venv + ensurepip (python3-venv)"
   if ! $DRY; then
      [ "$(git -C "$SYA" rev-parse HEAD 2>/dev/null)" = "$SYA_COMMIT" ] || fail "Shredded Yannakakis checkout $SYA at $SYA_COMMIT (PAPER_RUN_SYA; ../setup.sh)"
      [ -d "$SYA/benchmarks/ce/parquet-zstd" ] || fail "Shredded Yannakakis CE data $SYA/benchmarks/ce/parquet-zstd (../setup.sh)"
      command -v cargo > /dev/null || fail "command cargo (Rust nightly, for Shredded Yannakakis; ../setup.sh)"
   fi
   if [ ! -x "$OUT/venv/bin/python" ]; then
      { python3 -m venv "$OUT/.pipcheck" && "$OUT/.pipcheck/bin/pip" download --no-deps -q -d "$OUT/.pipcheck/dl" "duckdb==$DUCKDB_VERSION"; } > /dev/null 2>&1 \
         || fail "pip access for duckdb==$DUCKDB_VERSION (the kit creates $OUT/venv in phase 1)"
      rm -rf "$OUT/.pipcheck"
   fi
   local avail; avail=$(df -BG --output=avail "$REPO" | tail -1 | tr -dc 0-9); [ "$avail" -ge 150 ] || fail "150 GB free disk under $REPO (have ${avail} GB)"
   local mem; mem=$(awk '/MemTotal/{printf "%d", $2/1048576}' /proc/meminfo)
   $DRY || [ "$mem" -ge 200 ] || echo "NOTE: ${mem} GiB RAM; Eager without Collapsing needs ~59 GB on dblp_acyclic_216_03 (run without cap)"
   local load; load=$(cut -d' ' -f1 /proc/loadavg); [ "$(echo "$load < 2" | bc)" = 1 ] || echo "NOTE: load average $load -- is the machine idle?"
   echo "machine: $(hostname), $J threads, ${mem} GiB RAM, commit $SHA, out $OUT"
   [ $bad = 0 ]
}

# ---------------------------------------------------------------------------------------------------
# Generate the whole corpus for a variant, build, keep the binary; the active list = files with code (a 1-byte file has
# no cached plan). Lists of bottom-insert / stored-chain-reference queries from the files' `// query-stats:` line.
build_variant() {
   local build=$2 schema=${3:-ce} base=$1 t=$1
   [ "$schema" = ce ] || t=$schema-$1
   [ -x "$(exe "$t")" ] && [ -s "$(list "$t")" ] && return 0
   local mode=${VMODE[$base]} flags=${VFLAGS[$base]}
   log "build $t ($schema $mode -$flags) in $(basename "$build")"
   restore
   cmake --build "$build" --target benchAll -j"$J" > "$OUT/logs/build_$t.log" 2>&1 || die "initial build $t"
   local gen=(); $DRY && [ "$schema" = ce ] && gen=(-f "^($(paste -sd'|' "$DRYLIST"))\$")
   if [ "$schema" = ce ] && bi_only "$base"; then
      # The bottom-insert queries (TC's query-stats lines); the binary then holds and runs only these.
      [ -s "$(list bottom-insert)" ] || die "build $t needs $(list bottom-insert) (build TC first)"
      gen=(-f "^($(paste -sd'|' "$(list bottom-insert)"))\$")
   fi
   "$build/benchAll" "$schema" -m "$mode" -"$flags" "${gen[@]}" -r1 -w0 > "$OUT/logs/generate_$t.log" 2>&1 || { restore; die "generation $t (see logs/generate_$t.log)"; }
   cmake --build "$build" --target benchAll -j"$J" >> "$OUT/logs/build_$t.log" 2>&1 || { restore; die "build $t (see logs/build_$t.log)"; }
   local pat; pat="factDB/gen/query/query_${mode}_$(file_flags "$flags")_"
   # The files THIS generation wrote (`gen code: <file>` in its log), minus the 1-byte ones (no cached plan). Not a glob
   # over factDB/gen/query: `git checkout -- factDB/gen` keeps untracked files from earlier generations.
   sed -n 's|^gen code: ||p' "$OUT/logs/generate_$t.log" | sort -u | while read -r f; do [ "$(wc -c < "$f" 2>/dev/null || echo 0)" -gt 1 ] && basename "$f" .cpp; done \
      | sed "s|^$(basename "$pat")||" | grep -v '^query_' | sort -u > "$(list "$t").tmp"
   [ -s "$(list "$t").tmp" ] || die "no generated query with a plan for $t (see logs/generate_$t.log)"
   if [ "$base" = TC ]; then
      local pre=; [ "$schema" = ce ] || pre=$schema-
      # `   // query-stats: topInserts=.. bottomInserts=.. ... // <provenance>` (CodegenFactorized::close)
      ( cd "$(dirname "$pat")" && sed "s|^|$(basename "$pat")|; s|$|.cpp|" "$(list "$t").tmp" | xargs grep -l '^ *// query-stats: .* bottomInserts=[1-9]' ) 2>/dev/null | sed -E "s|^(.*/)?$(basename "$pat")(.*)\\.cpp|\\2|" | sort > "$(list "${pre}bottom-insert")"
      ( cd "$(dirname "$pat")" && sed "s|^|$(basename "$pat")|; s|$|.cpp|" "$(list "$t").tmp" | xargs grep -l '^ *// query-stats: .* storedChainLists=[1-9]' ) 2>/dev/null | sed -E "s|^(.*/)?$(basename "$pat")(.*)\\.cpp|\\2|" | sort > "$(list "${pre}chain-references")"
      grep -qh '^ *// query-stats:' "$pat"*.cpp 2>/dev/null || die "TC files carry no query-stats line"
      for f in $(sed "s|^|$pat|; s|$|.cpp|" "$(list "$t").tmp"); do [ "$(wc -c < "$f")" -gt 1 ] && printf '%s\t%s\n' "$(basename "$f" .cpp | sed "s|$(basename "$pat")||")" "$(grep -m1 '^ *// query-stats:' "$f" | sed -E 's|^ *// query-stats: ||; s| *//.*||')"; done > "$OUT/lists/query-stats-$t.tsv"
   fi
   cp "$build/benchAll" "$(exe "$t")"
   mv "$(list "$t").tmp" "$(list "$t")"
   restore
   log "built $t: $(wc -l < "$(list "$t")") queries"
}

phase_build() {
   mkdir -p "$OUT/bin" "$OUT/lists" "$OUT/logs"
   if $DRY; then
      [ -s "$DRYLIST" ] || printf '%s\n' dblp_acyclic_201_00 dblp_acyclic_216_03 dblp_cyclic_q3_00 epinions_cyclic_q6_41 epinions_acyclic_202_00 hetio_acyclic_204_00 job_acyclic_106_00 watdiv_acyclic_201_00 yago_cyclic_Cycle_6_38 yago_acyclic_Tree_6_00 > "$DRYLIST"
   fi
   git diff --quiet -- "${BYPRODUCTS[@]}" || die "registry byproducts carry edits; refusing to overwrite them"
   [ -f "$BUILD/build.ninja" ] || cmake -S "$REPO" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_COMPILER="$(command -v "$CXX_BIN")" -DCMAKE_C_COMPILER="$(command -v "$CC_BIN")" > "$OUT/logs/configure.log" 2>&1 || die "configure $BUILD"
   ls bench/data/ce/*.csv.tbl > /dev/null 2>&1 || { cmake --build "$BUILD" --target genTblFromCSV -j"$J" > "$OUT/logs/tbl.log" 2>&1 && "$BUILD/genTblFromCSV" >> "$OUT/logs/tbl.log" 2>&1 || die "genTblFromCSV"; }
   # TC first: its query-stats lines give the bottom-insert list the BI-only variants are generated for.
   for t in TC F E IV T "${BI_VARIANTS[@]}" "${NOCACHE_VARIANTS[@]}" "${OUTPUT_VARIANTS[@]}"; do build_variant "$t" "$BUILD"; done
   # The query list every competitor runs: the queries Flat runs (the same corpus filter as ours).
   cp "$(list F)" "$(list competitors)"
   if [ ! -x "$OUT/venv/bin/python" ]; then
      log "venv with duckdb==$DUCKDB_VERSION"
      python3 -m venv "$OUT/venv" && "$OUT/venv/bin/pip" install -q "duckdb==$DUCKDB_VERSION" > "$OUT/logs/venv.log" 2>&1 || die "venv"
   fi
   if [ ! -s "$OUT/umbra_le/umbra.db" ]; then
      log "Umbra LE: load CE"
      local only=(); $DRY && only=(--only-needed-tables --queries "$DRYLIST")
      python3 -I bench/py/ce_umbra_le.py load --db "$OUT/umbra_le" --repo "$REPO" "${only[@]}" "${DOCKER_MEM[@]}" > "$OUT/logs/umbra-load.log" 2>&1 || { rm -rf "$OUT/umbra_le"; die "Umbra LE load (logs/umbra-load.log)"; }
   fi
   meta build "${COUNT_VARIANTS[@]}" "${BI_VARIANTS[@]}" "${NOCACHE_VARIANTS[@]}" "${OUTPUT_VARIANTS[@]}"
}

# ---------------------------------------------------------------------------------------------------
# Timing of one of our variants: every family in its own process (run-family.sh: per-query limit, failures recorded).
time_variant() {
   local t=$1 dir=$2 warm=${3:-$WARMUPS} runs=${4:-$RUNS}
   # an SSB variant is named <schema>-<variant>, e.g. ssb_sf10-TC: one family, the whole schema
   local base=${t#ssb_sf*-} schema=ce fams=("${FAMILIES[@]}")
   [ "$base" = "$t" ] || { schema=${t%%-*}; fams=("ssb ^${schema}_query_"); }
   mkdir -p "$dir"
   for fam in "${fams[@]}"; do
      set -- $fam
      local name=$1 rx=$2
      [ -f "$dir/$t.$name.done" ] && continue
      # (a dry run's binaries hold only the dry-run queries, so the family regex needs no restriction)
      log "  timing $t $name"
      PAPER_RUN_SCHEMA=$schema "$KIT/run-family.sh" "$(exe "$t")" "${VMODE[$base]}" "${VFLAGS[$base]}" "$rx" "$dir/$t.$name.txt" --timeout "$TIMEOUT" --warmups "$warm" --runs "$runs" || log "  timing $t $name: family stopped (see $dir/$t.$name.txt)"
      touch "$dir/$t.$name.done"
      restore
   done
   if [ "$schema" = ce ]; then cat "$dir/$t".{dblp1,dblp2,epinions,hetio,job,watdiv,yago}.txt > "$dir/$t.txt" 2>/dev/null
   else cp "$dir/$t.ssb.txt" "$dir/$t.txt"; fi
}

# Memory of one of our variants: one process per query (scripts/measure-memory.sh with the variant's binary), no cap.
memory_variant() {
   local t=$1 dir=$2 lst=${3:-$(list "$1")}
   local base=${t#ssb_sf*-} schema=ce; [ "$base" = "$t" ] || schema=${t%%-*}
   mkdir -p "$dir/$t"
   local tag=${VFLAGS[$base]}; [ "${VMODE[$base]}" = CodegenFactorized ] || tag=${VMODE[$base]}_${VFLAGS[$base]}
   cp "$(exe "$t")" "$dir/$t/benchAll_$tag"
   log "  memory $t ($(wc -l < "$lst") queries)"
   scripts/measure-memory.sh --schema "$schema" --mode "${VMODE[$base]}" --flags "${VFLAGS[$base]}" --out "$dir/$t" --list "$lst" --warmups 0 --runs 1 \
      --mem "${PAPER_RUN_MEM:-none}" --timeout "$TIMEOUT" > "$dir/$t.log" 2>&1 || log "  memory $t: exit $? (see $dir/$t.log)"
   rm -f "$dir/$t/benchAll_$tag"
   restore
}

# duckdb_pass <out> <query list> [ce_duckdb.py args]
duckdb_pass() {
   local file=$1 qlist=$2; shift 2
   local only=(); $DRY && [ "$qlist" = "$(list competitors)" ] && only=(--only-needed-tables)
   local cap=(); $DRY && cap=(-p MemoryMax="$PAPER_RUN_MEM" -p MemorySwapMax=0)
   # A crash ends the process; the runner resumes behind the query recorded as killed.
   local tries=0
   while ! grep -q '^# done' "$file" 2>/dev/null; do
      tries=$((tries + 1)); [ $tries -le 50 ] || { log "  DuckDB: giving up after 50 restarts"; break; }
      systemd-run --user --scope -q "${cap[@]}" "$OUT/venv/bin/python" -I bench/py/ce_duckdb.py --queries "$qlist" --out "$file" \
         --timeout "$TIMEOUT" --threads "$J" --repo "$REPO" "${only[@]}" "$@" >> "$file.log" 2>&1
      rc=$?
      if [ $rc != 0 ] && ! grep -q '^# done' "$file"; then
         q=$(awk '/^queryname: /{q=$2} /^exit: /{q=""} END{print q}' "$file")
         [ -n "$q" ] && echo "exit: killed ($rc)" >> "$file"
         log "  DuckDB process exit $rc in ${q:-loading}"
         [ -n "$q" ] || break
      fi
   done
}

phase_count() {
   local d=$OUT/count
   for t in "${COUNT_VARIANTS[@]}" "${BI_VARIANTS[@]}"; do log "count timing $t"; time_variant "$t" "$d/timing"; done
   log "count timing DuckDB"; duckdb_pass "$d/timing/duckdb.txt" "$(list competitors)" --warmups "$WARMUPS" --runs "$RUNS"
   # The DuckDB driver does not check counts: compare them against -- Result size here
   python3 -I "$KIT/check-counts.py" "$d/timing/duckdb.txt" bench/ce/queries "$d/timing/duckdb.check.tsv" >> "$d/timing/duckdb.txt.log" 2>&1 \
      || log "  DuckDB counts: not all ok (see $d/timing/duckdb.check.tsv)"
   local cfg name
   for cfg in "${UMBRA_CE_CONFIGS[@]}"; do
      name=umbra_le; [ "$cfg" = none ] || name=umbra_le_${cfg//-/_}
      log "count timing Umbra --le-config $cfg ($name)"
      python3 -I bench/py/ce_umbra_le.py run --db "$OUT/umbra_le" --repo "$REPO" --le-config "$cfg" --queries "$(list competitors)" --out "$d/timing/$name.txt" \
         --warmups "$WARMUPS" --runs "$RUNS" --timeout "$TIMEOUT" "${DOCKER_MEM[@]}" >> "$d/timing/$name.log" 2>&1 || log "  $name: exit $?"
      # run cannot see Umbra's counts (umbra_sql under `script` prints no rows): one more pass in a pipe, against -- Result size
      log "count $name: counts"
      python3 -I bench/py/ce_umbra_le.py check --db "$OUT/umbra_le" --repo "$REPO" --le-config "$cfg" --queries "$(list competitors)" --out "$d/timing/$name.check.tsv" \
         --timeout "$TIMEOUT" "${DOCKER_MEM[@]}" >> "$d/timing/$name.log" 2>&1 || log "  $name counts: not all ok (see $d/timing/$name.check.tsv)"
   done
   for t in "${COUNT_VARIANTS[@]}" "${BI_VARIANTS[@]}"; do log "count memory $t"; memory_variant "$t" "$d/memory"; done
   log "count: no DuckDB / Umbra LE memory (decided)"
   meta count "${COUNT_VARIANTS[@]}" "${BI_VARIANTS[@]}"
}

phase_output() {
   local d=$OUT/output
   for t in "${OUTPUT_VARIANTS[@]}"; do ( build_variant "$t" "$BUILD" ) || { restore; log "output: build $t failed"; return 1; }; done
   for t in "${OUTPUT_VARIANTS[@]}"; do log "output timing $t"; time_variant "$t" "$d/timing"; done
   # Flat's -o memory differs from its count memory; TCo's backs the paper's full-output memory claim. The other
   # factorized -o memories equal their count memory.
   for t in Fo TCo; do log "output memory $t"; memory_variant "$t" "$d/memory"; done
   log "output: no -o for DuckDB / Umbra LE (decided)"
   meta output "${OUTPUT_VARIANTS[@]}"
}

phase_nocache() {
   for t in "${NOCACHE_VARIANTS[@]}"; do ( build_variant "$t" "$BUILD" ) || { restore; log "nocache: build $t failed"; return 1; }; done
   for t in "${NOCACHE_VARIANTS[@]}"; do log "nocache timing $t"; time_variant "$t" "$OUT/nocache/timing"; done
   meta nocache "${NOCACHE_VARIANTS[@]}"
}

# The unchained table (letter u, setting codegen.unchainedHashTable), timing only: count(*) and full output. The
# chaining arms are this run's phases count and output. Skipped, and not marked done, while the commit has no switch u.
phase_ucount() {
   git grep -q 'codegen.unchainedHashTable' -- factDB || { log "ucount: no switch u (codegen.unchainedHashTable) in $SHA, phase skipped"; return 1; }
   mkdir -p "$OUT/bin" "$OUT/lists" "$OUT/logs"
   [ -f "$BUILD/build.ninja" ] || die "ucount: $BUILD is not configured (run phase build once, or configure it as phase_build does)"
   local d=$OUT/ucount t
   for t in "${UCOUNT_VARIANTS[@]}"; do ( build_variant "$t" "$BUILD" ) || { restore; log "ucount: build $t failed"; return 1; }; done
   for t in "${UCOUNT_VARIANTS[@]}"; do log "ucount timing $t"; time_variant "$t" "$d/timing"; done
   meta ucount "${UCOUNT_VARIANTS[@]}"
}

# Microbenchmarks: every chain sweep of bench/chains, count(*) and -o, in Flat, Eager / Index Views / Telescoping without
# Collapsing (none/htv/lazy), Telescoping and Eager with it (lazyk/nonek). chains.sh runs every configuration and mode in
# a process of its own (memory pass 1+3 runs, timing pass W+R runs). chainsCollapsing: one bottom insert, p parents x m
# tuples per key. `--only micro` measures only sweeps without a .done file, but rewrites meta-micro.json with the current
# commit, so keep the old one aside first.
MICRO_TYPES=(chainsBreakers chainsBottomInsert chainsRightDeep chainsRequired chainsNested chainsCollapsing)
MICRO_MODES="flat none htv lazy nonek htvk lazyk"
# Step `uniform`: chainsUniform, the redundancy matrix with one table shape (S^d, B^d, J^d on one shared key, d in
# 1, 4, 8, 12, 16), count(*) only, with count caching; |S| is divisible by every d. Run under a cap, unlike the sweeps:
# Eager stores |S| d^2 combinations in J BI (B TI S), which takes tens of GB at d = 16.
MICRO_UNIFORM_ROWS=4032000
MICRO_UNIFORM_MEM=${MICRO_UNIFORM_MEM:-160G}
micro_step() { [[ " ${MICRO_STEPS//,/ } " == *" $1 "* ]]; }
phase_micro() {
   local d=$OUT/micro t v
   mkdir -p "$d"
   META_EXTRA="\"micro_steps\": \"$MICRO_STEPS\", \"micro_uniform\": {\"rows\": $MICRO_UNIFORM_ROWS, \"memory_cap\": \"$MICRO_UNIFORM_MEM\"}"
   if $DRY; then
      local rc=0
      if micro_step sweeps; then
         log "micro (dry): chains --spec L16-bi4s, 100k rows"
         bench/scripts/chains.sh chains "$d/dry" --spec L16-bi4s --rows 100000 --modes "$MICRO_MODES" --warmups 0 --runs 1 \
            --allow-main --mem "$PAPER_RUN_MEM" --timeout "$TIMEOUT" > "$d/dry.log" 2>&1 || { log "micro dry: exit $? (see $d/dry.log)"; rc=1; }
         restore
      fi
      if micro_step uniform; then
         log "micro (dry): chainsUniform, 48k rows"
         bench/scripts/chains.sh chainsUniform "$d/dry-uniform" --rows 48000 --modes "$MICRO_MODES" --warmups 0 --runs 1 \
            --allow-main --mem "$PAPER_RUN_MEM" --timeout "$TIMEOUT" > "$d/dry-uniform.log" 2>&1 || { log "micro dry uniform: exit $? (see $d/dry-uniform.log)"; rc=1; }
         restore
      fi
      META_EXTRA="\"micro_steps\": \"$MICRO_STEPS\", \"micro_uniform\": {\"rows\": 48000, \"memory_cap\": \"$PAPER_RUN_MEM\"}"
      meta micro; META_EXTRA=
      return $rc
   fi
   # --allow-main: the kit runs in a checkout of its own (the CE phases generate into it as well); chains.sh refuses a
   # main checkout without it. A sweep that fails is not marked done, so the phase is not either and a rerun repeats
   # that sweep (chains.sh resumes inside it).
   local failed=0
   micro_step sweeps || log "micro: step sweeps not selected (--micro \"$MICRO_STEPS\")"
   micro_step sweeps && for t in "${MICRO_TYPES[@]}"; do
      for v in count output; do
         [ -f "$d/$t-$v.done" ] && continue
         local o=(); [ $v = output ] && o=(--output)
         log "micro $t $v"
         if bench/scripts/chains.sh "$t" "$d/$t-$v" "${o[@]}" --modes "$MICRO_MODES" --warmups "$WARMUPS" --runs "$RUNS" \
               --mem none --timeout "$TIMEOUT" --allow-main > "$d/$t-$v.log" 2>&1; then
            touch "$d/$t-$v.done"
         else
            log "micro $t $v: exit $? (see $d/$t-$v.log)"; failed=1
         fi
         restore
      done
   done
   if micro_step uniform && [ ! -f "$d/chainsUniform-count.done" ]; then
      log "micro chainsUniform count"
      if bench/scripts/chains.sh chainsUniform "$d/chainsUniform-count" --rows "$MICRO_UNIFORM_ROWS" \
            --modes "$MICRO_MODES" --warmups "$WARMUPS" --runs "$RUNS" --mem "$MICRO_UNIFORM_MEM" --timeout "$TIMEOUT" \
            --allow-main > "$d/chainsUniform-count.log" 2>&1; then
         touch "$d/chainsUniform-count.done"
      else
         log "micro chainsUniform count: exit $? (see $d/chainsUniform-count.log)"; failed=1
      fi
      restore
   fi
   meta micro; META_EXTRA=
   return $failed
}

# Umbra on SSB in one configuration of ce_umbra_le.py --le-config: none = the image's defaults ("Umbra", file
# umbra_le), official = Birler et al.'s lookup & expand configuration ("Umbra L&E", file umbra_le_official, as on CE).
# Both run on the same database, loaded with the image's defaults (load takes no --le-config). Runs the Flat list of the
# SSB schema, so the ssb phase's lists must exist.
umbra_ssb() {
   local cfg=$1 sf=10; $DRY && sf=1
   local schema=ssb_sf$sf d=$OUT/ssb/timing name=umbra_le; [ "$cfg" = none ] || name=umbra_le_${cfg//-/_}
   [ -s "$(list "$schema-F")" ] || { log "ssb $name: no query list $(list "$schema-F") (run phase ssb first)"; return 1; }
   mkdir -p "$d"
   log "ssb $name (--le-config $cfg)"
   if [ ! -s "$OUT/umbra_le_$schema/umbra.db" ]; then
      python3 -I bench/py/ce_umbra_le.py load --db "$OUT/umbra_le_$schema" --repo "$REPO" --bench-dir "bench/ssb/sf$sf" "${DOCKER_MEM[@]}" > "$OUT/logs/umbra-load-$schema.log" 2>&1 || { rm -rf "$OUT/umbra_le_$schema"; log "ssb: Umbra LE load failed"; return 1; }
   fi
   python3 -I bench/py/ce_umbra_le.py run --db "$OUT/umbra_le_$schema" --repo "$REPO" --bench-dir "bench/ssb/sf$sf" --query-dir "bench/ssb/sf$sf" \
      --le-config "$cfg" --queries "$(list "$schema-F")" --out "$d/$name.txt" --warmups "$WARMUPS" --runs "$RUNS" --timeout "$TIMEOUT" "${DOCKER_MEM[@]}" >> "$d/$name.log" 2>&1 || log "  $name ssb: exit $?"
   python3 -I bench/py/ce_umbra_le.py check --db "$OUT/umbra_le_$schema" --repo "$REPO" --bench-dir "bench/ssb/sf$sf" --query-dir "bench/ssb/sf$sf" \
      --le-config "$cfg" --queries "$(list "$schema-F")" --out "$d/$name.check.tsv" --timeout "$TIMEOUT" "${DOCKER_MEM[@]}" >> "$d/$name.log" 2>&1 \
      || log "  $name ssb counts: not all ok (see $d/$name.check.tsv)"
}

# SSB (SF10; the dry run SF1): our systems (count and memory) and Umbra in two configurations.
phase_ssb() {
   local sf=10; $DRY && sf=1
   local schema=ssb_sf$sf d=$OUT/ssb v
   [ -s "bench/data/ssb/sf$sf/lineorder.tbl" ] || { log "ssb: bench/data/ssb/sf$sf missing (bench/ssb/setup.sh $sf)"; return 1; }
   # In a subshell: a variant without any cached plan makes build_variant die; that must end this phase only, not the
   # whole run.
   for v in F E IV T TC; do
      ( build_variant "$v" "$BUILD" "$schema" ) || { restore; log "ssb: build $v failed (no cached plans for $schema?), phase skipped"; return 1; }
   done
   for v in F E IV T TC; do log "ssb timing $v"; time_variant "$schema-$v" "$d/timing"; done
   for v in F E IV T TC; do log "ssb memory $v"; memory_variant "$schema-$v" "$d/memory"; done
   log "ssb: no DuckDB (decided)"
   umbra_ssb none || return 1
   umbra_ssb official || return 1
   local vs=(); for v in F E IV T TC; do vs+=("$schema-$v"); done
   meta ssb "${vs[@]}"
}

# Shredded Yannakakis on CE: the authors' runner, unchanged (experiments/ce/run.sh: every config in experiments/ce/configs,
# the Yannakakis plan and the binary-join plan, 10 repetitions each, query time only; it asserts that both plans give the
# same result). Its output stays in the checkout; the phase copies it into <out>/sya. No per-query limit: the runner has
# none. Counts are compared with ours by the analysis, from run_ce.log.
phase_sya() {
   $DRY && { log "sya: not in a dry run (the runner has no query subset)"; return 0; }
   local d=$OUT/sya ce=$SYA/experiments/ce
   [ "$(git -C "$SYA" rev-parse HEAD 2>/dev/null)" = "$SYA_COMMIT" ] || { log "sya: $SYA is not a checkout of $SYA_COMMIT"; return 1; }
   # run.sh needs output_revision/ not to exist: an earlier run's is moved aside, never overwritten
   [ -e "$ce/output_revision" ] && mv "$ce/output_revision" "$ce/output_revision.before-$SHA"
   mkdir -p "$d"
   log "sya: experiments/ce/run.sh in $SYA"
   ( cd "$ce" && ./run.sh ) > "$d/run_ce.log" 2>&1 || { log "sya: run.sh exit $? (see $d/run_ce.log)"; return 1; }
   cp "$ce/timings_revision.csv" "$d/" && cp -r "$ce/output_revision" "$d/" || { log "sya: copying the results failed"; return 1; }
   META_EXTRA="\"sya\": {\"repo\": \"$SYA\", \"commit\": \"$SYA_COMMIT\", \"rustc\": \"$(rustc +nightly --version 2>/dev/null)\"}"
   meta sya; META_EXTRA=
}

phase_summary() {
   local s=$OUT/summary.tsv
   echo -e "phase\tsystem\tqueries_listed\tcompleted\ttimeout\tkilled\tmismatch\tother_failures" > "$s"
   for ph in count output nocache ucount ssb; do
      for f in "$OUT/$ph"/timing/*.txt "$OUT/$ph"/*.txt; do
         [ -f "$f" ] || continue
         case $f in *.status.tsv|*.log|*.dblp1.txt|*.dblp2.txt|*.epinions.txt|*.hetio.txt|*.job.txt|*.watdiv.txt|*.yago.txt|*.ssb.txt) continue ;; esac
         local sys; sys=$(basename "$f" .txt)
         local listed=""; [ -f "$(list "$sys")" ] && listed=$(wc -l < "$(list "$sys")")
         if [ -z "$listed" ] && [ "$sys" != "${sys#duckdb}" -o "$sys" != "${sys#umbra}" ]; then
            # the competitors run the Flat list of their workload: CE's, or the SSB schema's
            local fl; fl=$(ls "$OUT"/lists/ssb_sf*-F.txt 2>/dev/null | head -1)
            if [ "$ph" = ssb ] && [ -n "$fl" ]; then listed=$(wc -l < "$fl"); else listed=$(wc -l < "$(list competitors)"); fi
         fi
         awk -v ph="$ph" -v sys="$sys" -v listed="$listed" '
            /\[s\] execution:/ {ok++}
            /^paper-run: .* exit 124/ || /^exit: 124/ {to++}
            /^paper-run: .* exit 137/ || /^exit: (137|killed)/ {kill++}
            /^paper-run: .* exit 134/ {mm++}
            /^paper-run: .* exit / && !/exit (124|134|137)/ {other++}
            /^exit: [1-9]/ && !/^exit: (124|137)/ {other++}
            END {printf "%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\n", ph, sys, listed, ok, to, kill, mm, other}' "$f" >> "$s"
      done
   done
   # sya: listed = the runner's configs, completed = queries with a timing (both plans, every repetition: the analysis checks)
   [ -f "$OUT/sya/timings_revision.csv" ] && printf 'sya\tshredded_yannakakis\t%s\t%s\t0\t0\t0\t0\n' \
      "$(ls "$SYA/experiments/ce/configs" 2>/dev/null | wc -l)" "$(tail -n +2 "$OUT/sya/timings_revision.csv" | cut -d, -f4 | sort -u | wc -l)" >> "$s"
   # micro: one row per sweep and pass (system = <type>-<count|output>/<pass>); listed = configurations x modes. A sweep
   # that produced no configurations (chains.sh stopped before generating) is one row with listed `-` and 1 failure.
   local nmodes sw sweeps=(); nmodes=$(wc -w <<< "$MICRO_MODES")
   # The selected steps (--micro); a selected sweep that did not run is a failure row.
   if micro_step sweeps; then
      if $DRY; then sweeps=(dry); else for t in "${MICRO_TYPES[@]}"; do sweeps+=("$t-count" "$t-output"); done; fi
   fi
   if micro_step uniform; then if $DRY; then sweeps+=(dry-uniform); else sweeps+=(chainsUniform-count); fi; fi
   [ -d "$OUT/micro" ] || sweeps=()
   for sw in "${sweeps[@]}"; do
      local md=$OUT/micro/$sw
      if [ ! -s "$md/configs.tsv" ]; then printf 'micro\t%s\t-\t0\t0\t0\t0\t1\n' "$sw" >> "$s"; continue; fi
      local listed=$(( $(wc -l < "$md/configs.tsv") * nmodes ))
      for pass in timing memory; do
         if [ ! -f "$md/raw_$pass.txt" ]; then printf 'micro\t%s\t%s\t0\t0\t0\t0\t1\n' "$sw/$pass" "$listed" >> "$s"; continue; fi
         awk -v sys="$sw/$pass" -v listed="$listed" '
            /^exit: 0$/ {ok++} /^exit: 124$/ {to++} /^exit: (137|killed)/ {kill++} /^exit: 134$/ {mm++}
            /^exit: / && !/^exit: (0|124|134|137|killed)/ {other++}
            END {printf "micro\t%s\t%s\t%d\t%d\t%d\t%d\t%d\n", sys, listed, ok, to, kill, mm, other}' "$md/raw_$pass.txt" >> "$s"
      done
   done
   for d in "$OUT"/*/memory; do
      for m in "$d"/*/summary_*.tsv; do
         [ -f "$m" ] || continue
         awk -F'\t' -v f="$m" 'NR>1{n++; if ($2!="0") bad++} END{printf "memory %s: %d queries, %d with exit != 0\n", f, n, bad}' "$m"
      done
   done > "$OUT/summary-memory.txt"
   for c in "$OUT"/count/timing/umbra_le*.check.tsv "$OUT"/ssb/timing/umbra_le*.check.tsv "$OUT"/count/timing/duckdb.check.tsv; do
      [ -f "$c" ] && awk -F'\t' -v f="$c" 'NR>1{n++; if ($4!="ok") bad++} END{printf "competitor counts %s: %d queries, %d not ok\n", f, n, bad}' "$c"
   done >> "$OUT/summary-memory.txt"
   meta summary
   log "summary: $s"
}

# ---------------------------------------------------------------------------------------------------
PHASES=(check build count output nocache ucount micro ssb sya summary)
mkdir -p "$OUT/logs"
if $CHECK; then phase_check; exit $?; fi
log "paper run at $SHA on $(hostname) -> $OUT (dry run: $DRY)"
phase_check || die "prerequisites"
# --from/--only take a phase number or name
index_of() { local i; for i in "${!PHASES[@]}"; do [ "${PHASES[$i]}" = "$1" ] || [ "$i" = "$1" ] && { echo "$i"; return; }; done; echo "unknown phase $1" >&2; exit 2; }
FROMIDX=$(index_of "$FROM") || exit 2
ONLYIDX=; [ -n "$ONLY" ] && { ONLYIDX=$(index_of "$ONLY") || exit 2; }
for i in "${!PHASES[@]}"; do
   p=${PHASES[$i]}
   [ "$p" = check ] && continue
   if [ -n "$ONLYIDX" ]; then [ "$i" = "$ONLYIDX" ] || continue; else [ "$i" -ge "$FROMIDX" ] || continue; fi
   [ -f "$OUT/$p.done" ] && [ -z "$ONLY" ] && { log "phase $p already done"; continue; }
   log "phase $p"
   if "phase_$p"; then touch "$OUT/$p.done"; log "phase $p done"; else log "phase $p did not finish"; fi
done
restore
log PAPER_RUN_DONE
