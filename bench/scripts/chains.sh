#!/bin/bash
# bench/scripts/chains.sh <type> <out> [--rows N] [--output] [--modes "none htv lazy flat"] [--warmups W] [--runs R]
#                         [--mem 40G] [--maxResult N] [--build <dir>] [--passes "memory timing"] [--spec <spec>]
#                         [--timeout 1800] [--sinkColumns <aliases>] [--allow-main]
#
# The chain microbenchmark (bench/chains/): every configuration of one benchArtificial sweep (<type>: chainsBreakers,
# chainsBottomInsert, chainsNested, chainsRequired, chainsRightDeep, chainsCollapsing, chainsUniform, or chains with --spec) in every mode, each run in a
# process of its own, as scripts/measure-memory.sh does for CE.
# Modes: none, htv, lazy, flat; nonek, htvk, lazyk are the factorized ones with Collapsing (-k); a trailing `u` adds
# UnchainedHashTable (-u, not with -k): flatu, noneu, htvu, lazyu. --mem none: no cap.
#
# 1. Generates every configuration in every mode (-p -v; --output adds -o, the output sink), builds benchArtificial in
#    <build> (default cmake-build-release), keeps the binary as <out>/benchArtificial and restores the four registry
#    byproducts. The configurations are the ones generation did not skip (--maxResult, 64-bit overflow).
# 2. Two passes per configuration and mode, each process inside `systemd-run --user --scope` with MemoryMax=<mem> and
#    no swap and a time limit of --timeout seconds per process: `memory` (--peakMemory, 1 warmup, 3 runs) and `timing`
#    (W warmups, R runs, default 5 and 10, as ce.sh).
#    The memory pass's times are not used: --peakMemory costs a /proc access per part border.
# 3. <out>/raw_<pass>.txt: benchArtificial's output per run, headed `config: <spec> mode: <mode>`, plus
#    `cgroup memory.peak`, `exit` and `wall`. <out>/summary.tsv: spec, mode, query, expected count, exit and median
#    execution time (timing pass), exit, peak and rss at start (memory pass, medians), cgroup peak, and the data's
#    fingerprint (ChainsDataGen's manifest hash; MISMATCH if the passes saw different data).
# Resumable: a (pass, config, mode) whose block ends with `exit:` is skipped; rerun with the same arguments.
# Runs in a worktree with its own build: benchArtificial writes its generated queries and the four registry files into
# the tree it was configured in, which in a shared main checkout breaks other people's work. --allow-main runs in the
# main checkout anyway, for a checkout nobody else uses (a benchmark machine; bench/paper_collapsing_telescopes/run/paper-run.sh passes it).
set -u
TYPE=${1:-} OUT=${2:-}
[ -n "$TYPE" ] && [ -n "$OUT" ] || { sed -n '2,28p' "$0"; exit 1; }
shift 2
ROWS=1000000 OUTPUT= MODES="none htv lazy flat" WARMUPS=5 RUNS=10 MEM=40G MAXRESULT= BUILD=cmake-build-release
PASSES="memory timing" SPEC= TIMEOUT=1800 SINKCOLS= ALLOW_MAIN=false
while [ $# -gt 0 ]; do
   case $1 in
      --rows) ROWS=$2; shift 2 ;;
      --output) OUTPUT=-o; shift ;;
      --modes) MODES=$2; shift 2 ;;
      --warmups) WARMUPS=$2; shift 2 ;;
      --runs) RUNS=$2; shift 2 ;;
      --mem) MEM=$2; shift 2 ;;
      --maxResult) MAXRESULT=$2; shift 2 ;;
      --build) BUILD=$2; shift 2 ;;
      --passes) PASSES=$2; shift 2 ;;
      --spec) SPEC=$2; shift 2 ;;
      --timeout) TIMEOUT=$2; shift 2 ;;
      --sinkColumns) SINKCOLS=$2; shift 2 ;;
      --allow-main) ALLOW_MAIN=true; shift ;;
      *) sed -n '2,28p' "$0"; exit 1 ;;
   esac
done
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel) || exit 1
cd "$ROOT" || exit 1
$ALLOW_MAIN || [ "$ROOT" != "$(git rev-parse --path-format=absolute --git-common-dir | xargs dirname)" ] || { echo "run in a worktree, not the main checkout (or --allow-main: nobody else uses this checkout)"; exit 1; }
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)

# mode -> generation mode, run mode and flags. A trailing `k` (nonek, htvk, lazyk): with Collapsing (-k); a trailing
# `u` (flatu, noneu, htvu, lazyu): with UnchainedHashTable (-u).
gen_mode() { [ "${1%u}" = flat ] && echo CodegenFlat || echo CodegenFactorized; }
run_mode() { [ "${1%u}" = flat ] && echo CodegenFlatPregen || echo CodegenFactorizedPregen; }
htv_flags() { local m=${1%[ku]}; case $m in htv) echo -h ;; lazy) echo -h -l ;; esac; case $1 in *k) echo -k ;; *u) echo -u ;; esac; }

# Generation runs the whole sweep in one process, every run one configuration of it (-t chains --spec).
COMMON=(--rows "$ROWS" -p -v)
[ -n "$OUTPUT" ] && COMMON+=(-o)
# Only these scans' columns go into the sink (needs --output); the query names get _cols_<aliases>.
[ -n "$SINKCOLS" ] && COMMON+=(--sinkColumns "$SINKCOLS")
GENARGS=(-t "$TYPE" "${COMMON[@]}")
[ -n "$MAXRESULT" ] && GENARGS+=(--maxResult "$MAXRESULT")
[ -n "$SPEC" ] && GENARGS+=(--spec "$SPEC")

EXE=$OUT/benchArtificial
BYPRODUCTS=(factDB/gen/query/CMakeLists.txt factDB/gen/QueryHandler.hpp factDB/gen/QueryImplementationBenchmark.cpp factDB/gen/queries.txt)
if [ ! -x "$EXE" ]; then
   echo "== generate $(date '+%F %T')"
   git diff --quiet -- "${BYPRODUCTS[@]}" || { echo "registry byproducts carry edits; refusing to overwrite them"; exit 1; }
   cmake --build "$BUILD" --target benchArtificial -j"$(nproc)" > "$OUT/build.log" 2>&1 || { echo "initial build failed"; exit 1; }
   # A fresh registry: only this sweep's queries get compiled in.
   : > factDB/gen/queries.txt
   : > "$OUT/generate.log"
   for m in $MODES; do
      # shellcheck disable=SC2046
      "$BUILD/benchArtificial" "${GENARGS[@]}" -m "$(gen_mode "$m")" $(htv_flags "$m") >> "$OUT/generate.log" 2>&1 ||
         { echo "generation failed ($m), see $OUT/generate.log"; git checkout -- "${BYPRODUCTS[@]}"; exit 1; }
   done
   echo "== build $(date '+%F %T')"
   cmake --build "$BUILD" --target benchArtificial -j"$(nproc)" >> "$OUT/build.log" 2>&1 ||
      { echo "build failed, see $OUT/build.log"; git checkout -- "${BYPRODUCTS[@]}"; exit 1; }
   cp "$BUILD/benchArtificial" "$EXE"
   git checkout -- "${BYPRODUCTS[@]}"
   { git rev-parse HEAD; git diff --stat; } > "$OUT/commit.txt"
fi
if [ "$MEM" = none ]; then CAPARGS=; else CAPARGS="-p MemoryMax=$MEM -p MemorySwapMax=0"; fi
CONFIGS=$OUT/configs.tsv
sed -nE 's/^chains: ([^ ]+) spec=([^ ]+) expected=([0-9]+)$/\2\t\1\t\3/p' "$OUT/generate.log" | sort -u > "$CONFIGS"
grep '^chains: SKIPPING' "$OUT/generate.log" | sort -u
echo "$(wc -l < "$CONFIGS") configurations x modes '$MODES', rows $ROWS${OUTPUT:+, output sink}, cap $MEM, timeout ${TIMEOUT}s"

INNER=$OUT/inner.sh
cat > "$INNER" <<'INNER_EOF'
#!/bin/bash
# timeout, exe, then benchArtificial's arguments: one run, then the scope's cgroup peak and the exit code (124: timed out).
limit=$1 exe=$2; shift 2
timeout -k 5 "$limit" "$exe" "$@" 2>&1
rc=$?
echo "cgroup memory.peak: $(cat /sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)/memory.peak 2>/dev/null)"
echo "exit: $rc"
INNER_EOF

for pass in $PASSES; do
   RAW=$OUT/raw_$pass.txt
   touch "$RAW"
   if [ "$pass" = memory ]; then PASSARGS=(--peakMemory -w 1 -r 3); else PASSARGS=(-w "$WARMUPS" -r "$RUNS"); fi
   echo "== $pass $(date '+%F %T')"
   while IFS=$'\t' read -r spec query expected; do
      for m in $MODES; do
         head="config: $spec mode: $m"
         awk -v h="$head" '$0==h{f=1} f&&/^exit: /{found=1; exit} END{exit !found}' "$RAW" && continue
         t0=$(date +%s.%N)
         # The arguments go through a file: systemd-run substitutes ${...} in its own arguments.
         # shellcheck disable=SC2046
         systemd-run --user --scope -q $CAPARGS \
            bash "$INNER" "$TIMEOUT" "$EXE" -t chains "${COMMON[@]}" --spec "$spec" -m "$(run_mode "$m")" $(htv_flags "$m") "${PASSARGS[@]}" \
            > "$OUT/current.txt" 2>&1
         grep -q '^exit: ' "$OUT/current.txt" || echo "exit: killed" >> "$OUT/current.txt"
         { echo "$head"; cat "$OUT/current.txt"; echo "wall: $(echo "$(date +%s.%N) - $t0" | bc)"; } >> "$RAW"
      done
   done < "$CONFIGS"
done
rm -f "$OUT/current.txt"
# Every benchArtificial run, a Pregen one too, rewrites QueryHandler.hpp and QueryImplementationBenchmark.cpp.
git checkout -- "${BYPRODUCTS[@]}"

python3 - "$OUT" <<'PY_EOF'
import re, sys, os
out = sys.argv[1]
def blocks(path):
    if not os.path.exists(path): return {}
    res, cur, lines = {}, None, []
    for line in open(path):
        line = line.rstrip('\n')
        m = re.match(r'config: (\S+) mode: (\S+)$', line)
        if m:
            cur = (m.group(1), m.group(2)); lines = []; res[cur] = lines
        elif cur: lines.append(line)
    return res
def median(lines, key):
    for l in lines:
        if key in l:
            m = re.search(r'([0-9.]+) median', l)
            return m.group(1) if m else ''
    return ''
def fingerprint(lines):
    for l in lines:
        m = re.match(r'chains: data \S+ \S+ fingerprint=(\S+)$', l)
        if m: return m.group(1)
    return ''
def field(lines, prefix):
    for l in lines:
        if l.startswith(prefix): return l[len(prefix):].strip()
    return ''
timing, memory = blocks(f'{out}/raw_timing.txt'), blocks(f'{out}/raw_memory.txt')
configs = [l.rstrip('\n').split('\t') for l in open(f'{out}/configs.tsv')]
modes = []
for k in list(timing) + list(memory):
    if k[1] not in modes: modes.append(k[1])
with open(f'{out}/summary.tsv', 'w') as f:
    f.write('spec\tmode\tquery\texpected\ttime_exit\ttime_s\tmem_exit\tpeak_bytes\trss_start_bytes\tcgroup_peak\tdata_fingerprint\n')
    for spec, query, expected in configs:
        for mode in modes:
            t, m = timing.get((spec, mode), []), memory.get((spec, mode), [])
            # Both passes of a configuration must have run on the same data.
            data = {fingerprint(t), fingerprint(m)} - {''}
            data = data.pop() if len(data) == 1 else ('MISMATCH ' + ' '.join(sorted(data)) if data else '')
            f.write('\t'.join([spec, mode, query, expected, field(t, 'exit:'), median(t, '[s] execution:'),
                               field(m, 'exit:'), median(m, '[byte] peak memory:'), median(m, '[byte] rss at start:'),
                               field(m, 'cgroup memory.peak:'), data]) + '\n')
PY_EOF
echo "== done $(date '+%F %T'): $OUT/summary.tsv; runs with exit != 0: $(grep -c '^exit: [^0]' "$OUT"/raw_*.txt | paste -sd' ')"
