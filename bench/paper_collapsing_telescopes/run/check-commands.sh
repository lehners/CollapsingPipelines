#!/bin/bash
# check-commands.sh <kit-script> <kit-rel-path> <helpers-rel-dir> <out-log> [paper-run args...]
#
# Runs the paper run kit in a FAKE repository where every external program is a stub that only appends its call to
# <out-log>: benchAll, cmake, git, docker, systemd-run, python3 (DuckDB, Umbra, check-counts), the venv python,
# run-family.sh, measure-memory.sh, chains.sh, df. Nothing is built, measured or started; the kit's own shell logic
# (phases, variant lists, flags, loops) runs for real. Paths are normalized (<repo>, <out>), so the logs of two kits
# are comparable with diff.
#   <kit-script>      the paper-run.sh to test (copied into the fake repo)
#   <kit-rel-path>    where the kit expects itself in the repo, e.g. bench/paper_collapsing_telescopes/run/paper-run.sh
#   <helpers-rel-dir> its helper dir (KIT), e.g. bench/paper_collapsing_telescopes/run; replaced by stubs
set -u
KITSRC=$(readlink -f "$1") KITREL=$2 HELPREL=$3 LOG=$(readlink -m "$4"); shift 4
F=$(mktemp -d "${TMPDIR:-/tmp}/paper-run-stub.XXXX")
trap 'rm -rf "$F"' EXIT
STUBS=$F/.stubs; mkdir -p "$STUBS"
: > "$LOG"

# The one stub: logs "<name> <args>", normalized; then does the minimum the kit needs to go on.
cat > "$STUBS/_stub" <<'EOF'
#!/bin/bash
name=$(basename "$0")
{ printf '%s' "$name"; for a in "$@"; do printf ' %s' "$a"; done; echo; } | sed "s|$FAKE_OUT|<out>|g; s|$FAKE_REPO|<repo>|g" >> "$STUB_LOG"
arg() { local k=$1; shift; while [ $# -gt 0 ]; do [ "$1" = "$k" ] && { echo "$2"; return; }; shift; done; }
case $name in
  git)
    case "$1" in
      -C) echo 2d75c9670cd693378dc5f4fc72edc359dd4bb6d1 ;;   # git -C <Shredded Yannakakis checkout> rev-parse HEAD
      rev-parse) [ "${2:-}" = --short ] && echo abc1234 || echo abc1234abc1234abc1234abc1234abc1234abc12 ;;
      grep) exit 0 ;;   # the commit has the switch u
      status) ;;        # clean tree
    esac ;;
  docker) [ "$1 $2" = "image inspect" ] && echo sha256:stub ;;
  systemd-run)
    # pass the wrapped command on if it is a stub too (the venv python), so its effects (DuckDB's "# done") happen
    while [ $# -gt 0 ]; do case $1 in -p) shift 2 ;; -*) shift ;; *) break ;; esac; done
    [ $# -gt 0 ] && [ "$(readlink -f "$1")" = "$STUB_DIR/_stub" ] && exec "$@" ;;
  df) printf 'Avail\n 999G\n' ;;
  python3)
    # python3 -m venv <dir>: create the venv's python as a stub
    if [ "$1" = -m ] && [ "$2" = venv ]; then mkdir -p "$3/bin"; ln -sf "$STUB_DIR/_stub" "$3/bin/python"; ln -sf "$STUB_DIR/_stub" "$3/bin/pip"; exit 0; fi
    [ "$1" = -c ] && exit 0
    # ce_umbra_le.py load --db <dir>: the database file the kit checks for
    case "$*" in *ce_umbra_le.py\ load*) d=$(arg --db "$@"); mkdir -p "$d"; echo x > "$d/umbra.db" ;; esac ;;
  python)
    # the venv's python running ce_duckdb.py: mark its output done
    o=$(arg --out "$@"); [ -n "$o" ] && echo '# done' >> "$o" ;;
  run.sh) echo "duration(µs),method,variant,query" > timings_revision.csv; echo "1,Yannakakis,flatten,q1" >> timings_revision.csv; mkdir -p output_revision ;;
  benchAll)
    # generation (mode without Pregen): write three query files (one with bottom inserts) and name them in the log
    schema=$1 mode=$(arg -m "$@") flags=
    for a in "$@"; do case $a in -[a-z]*) [ "$a" != -m ] && [ "${a:0:2}" != -r ] && [ "${a:0:2}" != -w ] && [ "${a:0:2}" != -f ] && flags=${a#-} ;; esac; done
    ff=$(printf '%s\n' npicbhlotku | fold -w1 | while read -r c; do case "$flags" in *"$c"*) printf '%s' "$c" ;; esac; done)
    if [ "$schema" = ce ]; then qs="dblp_acyclic_201_00 job_acyclic_106_00 yago_cyclic_Cycle_6_38"; else qs="${schema}_query_1_1 ${schema}_query_2_1"; fi
    mkdir -p "$FAKE_REPO/factDB/gen/query"
    for q in $qs; do
      f=$FAKE_REPO/factDB/gen/query/query_${mode}_${ff}_$q.cpp
      bi=0; [ "$q" = job_acyclic_106_00 ] && bi=1
      echo "   // query-stats: topInserts=1 bottomInserts=$bi storedChainLists=$bi" > "$f"
      echo "gen code: $f"
    done ;;
esac
exit 0
EOF
chmod +x "$STUBS/_stub"
for c in git cmake docker systemd-run python3 df cargo rustc; do ln -s _stub "$STUBS/$c"; done

# The fake repository: the kit under test, stubbed helpers, and the files phase_check looks for.
mkdir -p "$F/$(dirname "$KITREL")" "$F/$HELPREL" "$F/scripts" "$F/bench/scripts" "$F/bench/py" "$F/cmake-build-release" \
   "$F/factDB/gen/query" "$F/bench/data/ce" "$F/bench/data/ssb/sf10" "$F/bench/data/ssb/sf1" "$F/bench/ce/queries"
cp "$KITSRC" "$F/$KITREL"
for h in run-family.sh check-counts.py; do ln -s "$STUBS/_stub" "$F/$HELPREL/$h"; done
ln -s "$STUBS/_stub" "$F/scripts/measure-memory.sh"
ln -s "$STUBS/_stub" "$F/bench/scripts/chains.sh"
ln -s "$STUBS/_stub" "$F/cmake-build-release/benchAll"
touch "$F/cmake-build-release/build.ninja"
echo x > "$F/factDB/gen/estimates.db"
echo x > "$F/bench/data/ce/dblp1.csv"; echo x > "$F/bench/data/ce/dblp1.csv.tbl"
echo x > "$F/bench/data/ssb/sf10/lineorder.tbl"; echo x > "$F/bench/data/ssb/sf1/lineorder.tbl"
# the compiler check: the build dir is configured with the compiler the kit wants
echo "CMAKE_CXX_COMPILER:FILEPATH=$(command -v "${PAPER_RUN_CXX:-g++-15}" || echo /usr/bin/g++)" > "$F/cmake-build-release/CMakeCache.txt"

# a fake Shredded Yannakakis checkout (phase sya)
mkdir -p "$F/.sya/experiments/ce/configs" "$F/.sya/benchmarks/ce/parquet-zstd"; touch "$F/.sya/experiments/ce/configs/q1.json"
ln -s "$STUBS/_stub" "$F/.sya/experiments/ce/run.sh"
export PAPER_RUN_SYA=$F/.sya
OUT=$F/out
export PATH=$STUBS:$PATH STUB_LOG=$LOG STUB_DIR=$STUBS FAKE_REPO=$F FAKE_OUT=$OUT
# command -v g++-15 must succeed for phase_check (only looked up, never run)
command -v "${PAPER_RUN_CXX:-g++-15}" > /dev/null || { ln -s /usr/bin/true "$STUBS/g++-15"; ln -s /usr/bin/true "$STUBS/gcc-15"; }
bash "$F/$KITREL" "$F" --out "$OUT" "$@" > "$LOG.stdout" 2>&1
echo "kit exit $?" >> "$LOG"
# what the kit wrote besides the command log: its phase markers and per-phase metadata files
( cd "$OUT"* 2>/dev/null && ls *.done meta-*.json 2>/dev/null | sed 's/^/file /' ) >> "$LOG"
