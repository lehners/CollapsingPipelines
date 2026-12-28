#!/usr/bin/env bash
# Corpus-wide codegen sweep that leaves a durable, self-describing artifact.
#
#   scripts/sweep.sh --flags pvbickg                      # full NONE sweep (k: Collapsing, off without it)
#   scripts/sweep.sh --flags pvbichkg                     # full HTV sweep
#   scripts/sweep.sh --flags pvbickg --baseline sweeps/latest  # incremental: only changed outputs
#   scripts/sweep.sh --flags pvbickg --filter 'dblp_acyclic_2' # one family
#   scripts/sweep.sh --flags pvbickg --baseline sweeps/latest-none --strict-identity  # refactor gate
#   scripts/sweep.sh --flags pvbichlkg                    # LAZY
#   scripts/sweep.sh --flags pvbickg --ir-verify          # plus the IR self-checks (FACTDB_IR_VERIFY)
#   scripts/sweep.sh --selftest                           # prove each mode's files are found and a FAIL is seen
#
# Every query of the run gets one verdict in results.tsv: PASS / FAIL (syntax check of its generated file),
# REFUSED (generation threw, the message is the error column), CRASH (generation died otherwise), NOPLAN (no
# cached plan: benchAll writes a 1-byte file, nothing to check). A refused query does not end the run; see step 1.
#
# The artifact records two sha256 per generated file, so a later sweep with --baseline checks only what changed.
# The `fw::` writer stamps every generated line with its generator location (`// GenView.cpp(377:12)`), so the raw
# hash moves with any generator edit; the normalized hash (those comments stripped) tells whether the code changed.
#
# Reads nothing from the network. Writes into --out and (unavoidably) factDB/gen/, which it restores afterwards.
set -uo pipefail
# Byte-order collation for the whole script: a UTF-8 locale's `sort` ignores punctuation such as `_`, so hashes.tsv
# would depend on the runner's locale. `join` below also needs its inputs sorted in the collation it uses.
export LC_ALL=C

# ---------------------------------------------------------------------------------------------------
BUILD=${BUILD:-cmake-build-release}
MODE=CodegenFactorized
FLAGS=pvbickg
FILTER='.*'
OUTROOT=sweeps
BASELINE=
JOBS=$(nproc)
ALLOW_MAIN=false
KEEP_BYPRODUCTS=false
STRICT_IDENTITY=false
IR_VERIFY=false
SELFTEST=false
BREAK_ONE=false

usage() { sed -n '2,10p' "$0"; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
   case "$1" in
      --build)     BUILD=$2; shift 2 ;;
      --mode)      MODE=$2; shift 2 ;;
      --flags)     FLAGS=$2; shift 2 ;;
      -f|--filter) FILTER=$2; shift 2 ;;
      --out)       OUTROOT=$2; shift 2 ;;
      --baseline)  BASELINE=$2; shift 2 ;;
      -j|--jobs)   JOBS=$2; shift 2 ;;
      --allow-main)       ALLOW_MAIN=true; shift ;;
      --keep-byproducts)  KEEP_BYPRODUCTS=true; shift ;;
      --strict-identity)  STRICT_IDENTITY=true; shift ;;
      --ir-verify)        IR_VERIFY=true; shift ;;
      --selftest)         SELFTEST=true; shift ;;
      --break-one)        BREAK_ONE=true; shift ;;   # internal, for --selftest
      -h|--help)   usage 0 ;;
      *) echo "unknown argument: $1" >&2; usage 2 ;;
   esac
done

cd "$(dirname "$0")/.." || exit 1
ROOT=$PWD
BENCH=./$BUILD/benchAll
QUERYDIR=factDB/gen/query
BYPRODUCTS="$QUERYDIR/CMakeLists.txt factDB/gen/QueryHandler.hpp factDB/gen/QueryImplementationBenchmark.cpp factDB/gen/queries.txt"

step() { printf '\n\033[1m== %s\033[0m\n' "$*"; }
die()  { echo "error: $*" >&2; exit 1; }

# ---------------------------------------------------------------------------------------------------
# --selftest: for NONE, HTV and LAZY, a two-query sweep into a temporary directory with one generated file broken on
# purpose (--break-one) must find both of that mode's files, report exactly the broken one FAIL and the other PASS, and
# exit non-zero. Run it after changing this script.
SELFTEST_QUERIES='dblp_acyclic_201_0[01]'
if [ "$SELFTEST" = true ]; then
   TMP=$(mktemp -d "${TMPDIR:-/tmp}/sweep-selftest.XXXXXX")
   BAD=0
   for F in pvbickg pvbichkg pvbichlkg; do
      EXTRA=(); [ "$ALLOW_MAIN" = true ] && EXTRA=(--allow-main)
      "$ROOT/scripts/sweep.sh" --build "$BUILD" --flags "$F" -f "$SELFTEST_QUERIES" --out "$TMP" --break-one "${EXTRA[@]}" > "$TMP/$F.log" 2>&1
      RC=$?
      ART=$(ls -d "$TMP"/*-"$MODE$F"-* 2>/dev/null | head -1)
      WHY=
      if [ -z "$ART" ] || [ ! -f "$ART/results.tsv" ]; then WHY="no artifact (see $TMP/$F.log)"
      else
         FILES=$(wc -l < "$ART/hashes.tsv")
         NFAIL=$(awk -F'\t' '$2=="FAIL"' "$ART/results.tsv" | wc -l)
         NPASS=$(awk -F'\t' '$2=="PASS"' "$ART/results.tsv" | wc -l)
         FAILED=$(awk -F'\t' '$2=="FAIL" {print $1".cpp"}' "$ART/results.tsv")
         if [ "$FILES" -ne 2 ]; then WHY="found $FILES generated file(s), expected 2"
         elif [ "$NFAIL" -ne 1 ] || [ "$FAILED" != "$(cat "$ART/selftest-broken.txt")" ]; then WHY="the broken file was not the one FAIL ($NFAIL FAIL)"
         elif [ "$NPASS" -ne 1 ]; then WHY="$NPASS PASS, expected 1"
         elif [ "$RC" -eq 0 ]; then WHY="exit 0 despite a FAIL"
         fi
      fi
      if [ -n "$WHY" ]; then echo "selftest -$F: FAIL -- $WHY"; BAD=$((BAD + 1)); else echo "selftest -$F: ok"; fi
   done
   # A sub-sweep that died skipped its own restore.
   git checkout -- $BYPRODUCTS 2>/dev/null || true
   git checkout -- $(git ls-files -- "$QUERYDIR/query_*.cpp") 2>/dev/null || true
   [ "$BAD" -eq 0 ] && { rm -rf "$TMP"; echo SELFTEST_PASS; exit 0; }
   echo "logs and artifacts kept in $TMP"; echo SELFTEST_FAIL; exit 1
fi

# ---------------------------------------------------------------------------------------------------
# 0. Preflight.
#
# benchAll bakes CURRENT_SRC_DIR in at configure time: it reads and writes the tree it was CONFIGURED in, whatever $PWD
# is, so the main checkout's binary run from a worktree would overwrite files in the main checkout. Refuse by default.
if [ "$ALLOW_MAIN" != true ] && ! git rev-parse --git-dir 2>/dev/null | grep -q '/worktrees/'; then
   die "this is the main checkout, not a worktree.
  A sweep rewrites factDB/gen/ and other sessions may be working here. Create a worktree:
    git worktree add --detach ../factdb-sweep HEAD
    cd ../factdb-sweep
    ln -s $ROOT/bench/data bench/data
    ln -s $ROOT/factDB/gen/estimates.db factDB/gen/estimates.db
  then build benchAll there (see the header of scripts/sweep.sh).
  Override with --allow-main only if you are certain nobody else is using this tree."
fi

[ -x "$BENCH" ] || die "$BENCH not found or not executable. Build it first:
  cmake --build $BUILD --target benchAll -j\$(nproc)"
[ -e bench/data ] || die "bench/data missing (not in git). Symlink it from the main checkout."
[ -e factDB/gen/estimates.db ] || die "factDB/gen/estimates.db missing (not in git). Symlink it."

# A generator source newer than the binary means the sweep would measure stale code.
STALE=$(find factDB bench -name '*.cpp' -o -name '*.hpp' 2>/dev/null \
        | grep -v '^factDB/gen/' | xargs -r ls -t 2>/dev/null | head -1)
if [ -n "$STALE" ] && [ "$STALE" -nt "$BENCH" ]; then
   die "$STALE is newer than $BENCH -- rebuild before sweeping, or the artifact will misattribute."
fi

# The generated filename carries genModeString (KnownQueries.cpp): the CLI flags filtered into its order. `v` and `g`
# are not in it, so -pvbic and -pvbicg write the same path.
# The trailing newline matters: `read` drops a last line without one.
FILEFLAGS=$(printf '%s\n' "npicbhlotku" | fold -w1 | while read -r c; do
   case "$FLAGS" in *"$c"*) printf '%s' "$c" ;; esac
done)
PATTERN="$QUERYDIR/query_${MODE}_${FILEFLAGS}_"
case "$FLAGS" in
   *g*) GENERATOR=ir ;;
   *)   GENERATOR=legacy ;;
esac

# ---------------------------------------------------------------------------------------------------
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
SHA=$(git rev-parse --short HEAD 2>/dev/null || echo nogit)
# The working tree is routinely dirty during generator work, so the sha alone misrepresents what ran.
DIRTY=$(git diff HEAD -- factDB bench 2>/dev/null | sha256sum | cut -c1-12)
BUILDTYPE=$(grep -m1 '^CMAKE_BUILD_TYPE:' "$BUILD/CMakeCache.txt" 2>/dev/null | cut -d= -f2)
BUILDTYPE=${BUILDTYPE:-unknown}
OUT=$OUTROOT/$STAMP-$SHA-$MODE$FLAGS-$BUILDTYPE
# Absolutize both: the parallel syntax check runs from another directory and would not find a relative path.
case "$OUT" in /*) ;; *) OUT=$ROOT/$OUT ;; esac
case "$OUTROOT" in /*) ;; *) OUTROOT=$ROOT/$OUTROOT ;; esac
mkdir -p "$OUT/failures" || die "cannot create $OUT"

echo "sweep      : $OUT"
echo "generator  : $GENERATOR ($MODE, -$FLAGS -> files '*_${FILEFLAGS}_*')"
echo "build      : $BUILD ($BUILDTYPE)"
echo "baseline   : ${BASELINE:-none (full sweep)}"

# ---------------------------------------------------------------------------------------------------
# 1. Generate, in one sequential benchAll process (parallel ones would share the registry files it rewrites).
#    A refused shape or a crash ends benchAll, so the query it entered last (`queryname: <q>` in its log) is recorded
#    as REFUSED (with the `what()` message) or CRASH, excluded by a negative lookahead, and generation runs again.
step "generating (-$FLAGS, filter: $FILTER)"
# --ir-verify: the generator's own IR self-checks ([ir.verify], [ir.composition], [ir.cursors] (NONE only),
# [ir.deferred], [ir.declared], [ir.chainOwners]) run during generation and print one line each at benchAll's exit; evaluated below.
[ "$IR_VERIFY" = true ] && export FACTDB_IR_VERIFY=1
rm -f "$PATTERN"*.cpp
GENTSV=$OUT/generation.tsv
: > "$GENTSV"
EXCLUDED=()
ATTEMPT=0
GENRC=0
T0=$(date +%s)
while :; do
   ATTEMPT=$((ATTEMPT + 1))
   LOG=$OUT/generate-$ATTEMPT.log
   RUNFILTER=$FILTER
   if [ ${#EXCLUDED[@]} -gt 0 ]; then
      RUNFILTER="(?!($(IFS='|'; echo "${EXCLUDED[*]}"))\$)(?:$FILTER)"
   fi
   "$BENCH" ce -m "$MODE" -"$FLAGS" -f "$RUNFILTER" -r1 -w0 > "$LOG" 2>&1
   GENRC=$?
   [ "$GENRC" -eq 0 ] && break
   # The query benchAll entered last; a skipped one means it died outside any query, which is not a codegen verdict.
   CULPRIT=$(awk '/^queryname: /{q=$2; skipped=0} / skipped, not matching regex$/{skipped=1} END{if (!skipped) print q}' "$LOG")
   [ -n "$CULPRIT" ] || die "generation exited $GENRC outside any query -- see $LOG"
   MSG=$(grep -m1 -o 'what():.*' "$LOG" | sed -E 's/^what\(\): *//' | cut -c1-300 | tr -d '\t')
   if [ -n "$MSG" ]; then
      printf '%s\tREFUSED\t%s\n' "$CULPRIT" "$MSG" >> "$GENTSV"
   else
      printf '%s\tCRASH\texit %s\n' "$CULPRIT" "$GENRC" >> "$GENTSV"
   fi
   echo "  $CULPRIT: $( [ -n "$MSG" ] && echo refused || echo "crashed (exit $GENRC)")"
   # Its file is truncated or partial: never hash or check it.
   rm -f "${PATTERN}${CULPRIT}.cpp"
   EXCLUDED+=("$CULPRIT")
   [ ${#EXCLUDED[@]} -le 300 ] || die "more than 300 queries failed to generate -- see $GENTSV"
done
mv "$LOG" "$OUT/generate.log"
rm -f "$OUT"/generate-[0-9]*.log
T1=$(date +%s)
GEN_SECONDS=$((T1 - T0))
GENERATED=$(ls "$PATTERN"*.cpp 2>/dev/null | wc -l)
REFUSED=$(awk -F'\t' '$2=="REFUSED"' "$GENTSV" | wc -l)
CRASHED=$(awk -F'\t' '$2=="CRASH"' "$GENTSV" | wc -l)
echo "generated $GENERATED files in ${GEN_SECONDS}s ($ATTEMPT pass(es)); $REFUSED refused, $CRASHED crashed"

# The IR checks' exit lines, from the last generation pass (the only one that covered every query not excluded).
# A check fails on a non-zero `mismatches`/`failed`, [ir.deferred] on a deferred cursor its iterator requires, and
# the whole option when no [ir.verify] line came out at all (the checks did not run).
IR_FAILED=0
if [ "$IR_VERIFY" = true ]; then
   grep -a -E '^\[ir\.(verify|composition|cursors|declared|chainOwners)\] .*(mismatches|failed): |^\[ir\.deferred\] plans: ' "$OUT/generate.log" > "$OUT/ir-verify.txt"
   IR_FAILED=$(awk '
      /^\[ir\.deferred\]/ { if ($NF != 0) bad++; next }
      { if ($NF != 0) bad++ }
      /^\[ir\.verify\]/ { seen = 1 }
      END { print bad + (seen ? 0 : 1) }' "$OUT/ir-verify.txt")
   echo "IR self-checks: $( [ "$IR_FAILED" -eq 0 ] && echo OK || echo "$IR_FAILED FAILED")"
   sed 's/^/  /' "$OUT/ir-verify.txt"
fi

# ---------------------------------------------------------------------------------------------------
# 2. Hash. Content, not mtime: QueryParseContext truncates and rewrites every file unconditionally,
#    so after any run all mtimes are fresh and carry no information about what actually changed.
step "hashing"
T0=$(date +%s)
: > "$OUT/hashes.tsv"
# Column 4 is the provenance-normalized hash -- see the header. Kept as a trailing column so that every
# existing reader (`cut -f1,2`, `cut -f1`) and every 3-column baseline still work unchanged.
# The expression goes to a file rather than inline, so the parallel sh -c below needs no nested quoting.
cat > "$OUT/provenance.sed" <<'SED'
s@[[:space:]]*// [A-Za-z0-9_]+\.(hpp|cpp)\([0-9]+:[0-9]+\)[[:space:]]*$@@
SED
ls "$PATTERN"*.cpp 2>/dev/null | PSED="$OUT/provenance.sed" xargs -P "$JOBS" -I{} sh -c '
   f="$1"
   printf "%s\t%s\t%s\t%s\n" "$(basename "$f")" \
      "$(sha256sum "$f" | cut -d" " -f1)" \
      "$(date -u -r "$f" +%Y-%m-%dT%H:%M:%SZ)" \
      "$(sed -E -f "$PSED" "$f" | sha256sum | cut -d" " -f1)"
' _ {} >> "$OUT/hashes.tsv"
sort -o "$OUT/hashes.tsv" "$OUT/hashes.tsv"
T1=$(date +%s); HASH_SECONDS=$((T1 - T0))
echo "hashed $(wc -l < "$OUT/hashes.tsv") files in ${HASH_SECONDS}s (raw + normalized)"
# A query without a cached plan gets a 1-byte file ("Umbra Timed out" in the log): nothing to check. It is hashed
# like any file (identity gates compare it too) but gets the verdict NOPLAN instead of a vacuous PASS.
find "$(dirname "$PATTERN")" -maxdepth 1 -name "$(basename "$PATTERN")*.cpp" -size -2c -printf '%f\n' | sort > "$OUT/noplan.txt"

# ---------------------------------------------------------------------------------------------------
# 3. Decide what to syntax-check. With a baseline, only files whose CONTENT changed, plus anything
#    that was failing in the baseline (a fix elsewhere can repair a file whose own bytes moved, and a
#    file that still fails must not silently inherit a stale PASS).
CHECKLIST=$OUT/checked.txt
RAW_CHANGED=-1
NORM_CHANGED=-1
IDENTITY_KEY=none
if [ -n "$BASELINE" ] && [ -f "$BASELINE/hashes.tsv" ]; then
   BASECOLS=$(awk -F'\t' 'NR==1 {print NF; exit}' "$BASELINE/hashes.tsv")
   if ! head -1 "$BASELINE/hashes.tsv" | grep -q "^$(basename "$PATTERN")"; then
      echo "note: baseline was produced for different flags than '$(basename "$PATTERN")*' -- its hashes are not" >&2
      echo "      comparable, so every file counts as changed and it cannot serve as a gate." >&2
   fi
   # Files whose column $1 differs from the baseline's (or that the baseline never saw).
   changed_on() {
      join -j1 -v1 -o 0 <(cut -f1,"$1" "$OUT/hashes.tsv" | tr '\t' '~' | sort) \
                        <(cut -f1,"$1" "$BASELINE/hashes.tsv" | tr '\t' '~' | sort) \
         | cut -d'~' -f1
   }
   changed_on 2 > "$OUT/changed-raw.txt"
   RAW_CHANGED=$(wc -l < "$OUT/changed-raw.txt")
   if [ "${BASECOLS:-3}" -ge 4 ]; then
      # Key on the normalized hash: a file whose only change is a shifted provenance comment is
      # semantically the same translation unit and cannot compile differently, so re-checking it is pure
      # waste -- and that is the common case for any edit that moves a generator line.
      IDENTITY_KEY=normalized
      changed_on 4 > "$OUT/changed-normalized.txt"
      NORM_CHANGED=$(wc -l < "$OUT/changed-normalized.txt")
      cp "$OUT/changed-normalized.txt" "$CHECKLIST.changed"
      echo "changed: $RAW_CHANGED raw, $NORM_CHANGED normalized (provenance-only: $((RAW_CHANGED - NORM_CHANGED)))"
   else
      IDENTITY_KEY=raw
      NORM_CHANGED=$RAW_CHANGED
      cp "$OUT/changed-raw.txt" "$CHECKLIST.changed"
      echo "note: baseline has $BASECOLS columns (predates the normalized hash) -- keying on the raw hash," >&2
      echo "      so provenance-only moves cannot be told from real changes. Re-run the baseline to fix." >&2
   fi
   # Only baseline failures of files this run generated: a --filter may be narrower than the baseline.
   awk -F'\t' '$2 == "FAIL" {print $1".cpp"}' "$BASELINE/results.tsv" 2>/dev/null | sort \
      | join - <(cut -f1 "$OUT/hashes.tsv" | sort) > "$CHECKLIST.wasfail"
   sort -u "$CHECKLIST.changed" "$CHECKLIST.wasfail" > "$CHECKLIST"
   rm -f "$CHECKLIST.changed" "$CHECKLIST.wasfail"
   echo "incremental: $(wc -l < "$CHECKLIST") of $(wc -l < "$OUT/hashes.tsv") files need checking"
else
   cut -f1 "$OUT/hashes.tsv" > "$CHECKLIST"
   echo "full: checking all $(wc -l < "$CHECKLIST") files"
fi
# NOPLAN files are never checked (see step 2).
if [ -s "$OUT/noplan.txt" ]; then
   sort "$CHECKLIST" | join -v1 - "$OUT/noplan.txt" > "$CHECKLIST.tmp" && mv "$CHECKLIST.tmp" "$CHECKLIST"
fi

# --break-one (--selftest only): make the first file to be checked fail to compile, after hashing.
if [ "$BREAK_ONE" = true ]; then
   BROKEN=$(head -1 "$CHECKLIST")
   [ -n "$BROKEN" ] || die "--break-one: no file to break"
   echo 'static_assert(false, "sweep.sh --selftest: injected failure");' >> "$QUERYDIR/$BROKEN"
   echo "$BROKEN" > "$OUT/selftest-broken.txt"
fi

# --strict-identity is the gate for an output-neutral refactor: it asserts that nothing semantic moved.
# Checked for usability here, enforced at exit so the artifact is written either way.
if [ "$STRICT_IDENTITY" = true ]; then
   [ -n "$BASELINE" ] || die "--strict-identity needs --baseline"
   [ "$IDENTITY_KEY" = normalized ] || die "--strict-identity needs a baseline carrying the normalized-hash column (re-run the baseline sweep)"
fi

# ---------------------------------------------------------------------------------------------------
# 4. Syntax check. -fsyntax-only still instantiates everything the generated query() reaches, where essentially all
#    codegen bugs show, at ~1/5 the cost of -O3. It cannot see link errors, non-termination or wrong results.
step "syntax-checking $(wc -l < "$CHECKLIST") files with -j$JOBS"
FLAGFILE=$OUT/compile-flags.txt
python3 - "$BUILD" "$FLAGFILE" <<'PY' || die "could not extract compile flags from $BUILD/compile_commands.json"
import json, shlex, sys
build, out = sys.argv[1], sys.argv[2]
cc = json.load(open(f"{build}/compile_commands.json"))
ent = next(e for e in cc if "/factDB/" in e["file"] and e["file"].endswith(".cpp"))
cmd = shlex.split(ent.get("command") or " ".join(ent["arguments"]))
keep, skip = [], False
for a in cmd[1:]:
    if skip: skip = False; continue
    if a in ("-o", "-c"): skip = (a == "-o"); continue
    if a.endswith(".cpp") or a.endswith(".o"): continue
    keep.append(a)
open(out, "w").write(" ".join(shlex.quote(x) for x in keep))
PY

CHECKER=$OUT/.check-one.sh
cat > "$CHECKER" <<EOF
#!/bin/sh
f="$ROOT/$QUERYDIR/\$1"
err="$OUT/failures/\$(basename "\$1" .cpp).err"
if eval "c++ \$(cat "$FLAGFILE") -w -fsyntax-only \"\$f\"" > "\$err" 2>&1; then
   rm -f "\$err"; echo "PASS \$1"
else
   echo "FAIL \$1"
fi
EOF
chmod +x "$CHECKER"

T0=$(date +%s)
xargs -P "$JOBS" -n 1 "$CHECKER" < "$CHECKLIST" > "$OUT/check.raw" 2>&1
T1=$(date +%s); CHECK_SECONDS=$((T1 - T0))

# ---------------------------------------------------------------------------------------------------
# 5. results.tsv: query, status, provenance, first error. Provenance comes from the generated line
#    itself -- every emitted line is tagged `// File.cpp(line:col)` by the fw:: writer DSL, and the
#    compiler echoes the offending line, so the emitter is recoverable straight from the error text.
#    That attribution is what turns N failures into a histogram of root causes.
step "writing artifact"
{
   printf 'query\tstatus\tprovenance\terror\n'
   # Carry forward baseline verdicts for files not re-checked. Set difference in awk: `grep -vxF -f` with an empty
   # pattern file (nothing changed) behaves differently between grep versions.
   if [ -n "$BASELINE" ] && [ -f "$BASELINE/results.tsv" ]; then
      # FILENAME == CL, not NR == FNR: the checklist is empty when nothing changed, and NR == FNR would then take the
      # baseline for the checklist. Inherit verdicts only for files this run generated (the baseline may cover more).
      awk -F'\t' -v OFS='\t' -v CL="$CHECKLIST" -v HS="$OUT/hashes.tsv" -v NP="$OUT/noplan.txt" '
         FILENAME == CL { sub(/\.cpp$/, "", $1); recheck[$1] = 1; next }
         FILENAME == NP { sub(/\.cpp$/, "", $1); noplan[$1] = 1; next }
         FILENAME == HS { sub(/\.cpp$/, "", $1); generated[$1] = 1; next }
         FNR == 1 { next }                       # baseline header
         $1 != "" && ($1 in generated) && !($1 in recheck) && !($1 in noplan) && ($2 == "PASS" || $2 == "FAIL") { print $1, $2, $3, $4 }
      ' "$CHECKLIST" "$OUT/noplan.txt" "$OUT/hashes.tsv" "$BASELINE/results.tsv"
   fi
   sed -E 's/\.cpp$//; s/$/\tNOPLAN\t\t/' "$OUT/noplan.txt"
   # Refused and crashed queries have no file; their rows carry the generation message. Named like the files
   # (query_<mode>_<flags>_<name>) so every row of this artifact keys the same way.
   awk -F'\t' -v OFS='\t' -v P="$(basename "$PATTERN")" '{ print P $1, $2, "", $3 }' "$GENTSV"
   while read -r status file; do
      [ -n "$file" ] || continue
      q=${file%.cpp}
      if [ "$status" = PASS ]; then
         printf '%s\tPASS\t\t\n' "$q"
      else
         e=$OUT/failures/${q}.err
         prov=$(grep -ohE '// [A-Za-z]+\.(cpp|hpp)\([0-9]+:[0-9]+\)' "$e" 2>/dev/null | head -1 | sed 's|^// ||')
         msg=$(grep -m1 'error:' "$e" 2>/dev/null | sed 's/.*error: //' | cut -c1-160 | tr -d '\t')
         printf '%s\tFAIL\t%s\t%s\n' "$q" "${prov:-unknown}" "$msg"
      fi
   done < "$OUT/check.raw"
} > "$OUT/results.tsv"
rm -f "$OUT/check.raw" "$CHECKER"
# Sort the body, keep the header: rows arrive in completion order, and artifacts of identical input must compare equal.
{ head -1 "$OUT/results.tsv"; tail -n +2 "$OUT/results.tsv" | LC_ALL=C sort; } > "$OUT/results.tsv.sorted" \
   && mv "$OUT/results.tsv.sorted" "$OUT/results.tsv"

PASS=$(awk -F'\t' '$2=="PASS"' "$OUT/results.tsv" | wc -l)
FAIL=$(awk -F'\t' '$2=="FAIL"' "$OUT/results.tsv" | wc -l)
NOPLAN=$(awk -F'\t' '$2=="NOPLAN"' "$OUT/results.tsv" | wc -l)
TOTAL=$((PASS + FAIL + NOPLAN + REFUSED + CRASHED))
# A row with no known status means the harness misbehaved, not that a query failed: report it, do not count it as FAIL.
MALFORMED=$(( $(wc -l < "$OUT/results.tsv") - 1 - TOTAL ))
if [ "$MALFORMED" -ne 0 ]; then
   echo "warning: $MALFORMED malformed row(s) in results.tsv -- the harness misbehaved; numbers below cover only well-formed rows" >&2
fi
# Every generated file must have a verdict, its own or the baseline's (CHECKLIST is smaller in incremental mode, so
# compare with the file count). Refused and crashed queries have a verdict but no file.
EXPECTED=$(( $(wc -l < "$OUT/hashes.tsv") + REFUSED + CRASHED ))
if [ "$TOTAL" -ne "$EXPECTED" ]; then
   echo "warning: expected $EXPECTED verdict(s) (files + refused + crashed) but recorded $TOTAL" >&2
fi

cat > "$OUT/meta.json" <<EOF
{
  "stamp": "$STAMP",
  "git_sha": "$SHA",
  "worktree_diff_sha256": "$DIRTY",
  "generator": "$GENERATOR",
  "mode": "$MODE",
  "cli_flags": "$FLAGS",
  "file_flags": "$FILEFLAGS",
  "filter": "$FILTER",
  "build_dir": "$BUILD",
  "build_type": "$BUILDTYPE",
  "benchall_mtime": "$(date -u -r "$BENCH" +%Y-%m-%dT%H:%M:%SZ)",
  "benchall_bytes": $(stat -c %s "$BENCH"),
  "host": "$(hostname)",
  "cores": $(nproc),
  "baseline": "${BASELINE:-}",
  "files_generated": $(wc -l < "$OUT/hashes.tsv"),
  "identity_key": "$IDENTITY_KEY",
  "changed_raw": $RAW_CHANGED,
  "changed_normalized": $NORM_CHANGED,
  "strict_identity": $STRICT_IDENTITY,
  "ir_verify": $IR_VERIFY, "ir_verify_failed": $IR_FAILED,
  "files_checked": $(wc -l < "$CHECKLIST"),
  "total": $TOTAL, "pass": $PASS, "fail": $FAIL, "noplan": $NOPLAN, "refused": $REFUSED, "crashed": $CRASHED,
  "malformed_rows": $MALFORMED, "generation_passes": $ATTEMPT,
  "seconds": { "generate": $GEN_SECONDS, "hash": $HASH_SECONDS, "check": $CHECK_SECONDS }
}
EOF

{
   echo "# Sweep $STAMP"
   echo
   echo "| | |"
   echo "|---|---|"
   echo "| generator | \`$GENERATOR\` ($MODE, \`-$FLAGS\`) |"
   echo "| commit | \`$SHA\` (working-tree diff \`$DIRTY\`) |"
   echo "| build | $BUILD, **$BUILDTYPE** |"
   echo "| filter | \`$FILTER\` |"
   echo "| **result** | **$PASS / $TOTAL compile, $FAIL fail**; $REFUSED refused, $CRASHED crashed at generation, $NOPLAN without cached plan |"
   echo "| timing | generate ${GEN_SECONDS}s, hash ${HASH_SECONDS}s, check ${CHECK_SECONDS}s ($(wc -l < "$CHECKLIST") files) |"
   if [ "$NORM_CHANGED" -ge 0 ]; then
      echo "| vs baseline | $RAW_CHANGED raw hashes moved, **$NORM_CHANGED normalized** (keyed on \`$IDENTITY_KEY\`) |"
   fi
   if [ "$IR_VERIFY" = true ]; then
      echo "| IR self-checks | $( [ "$IR_FAILED" -eq 0 ] && echo "OK" || echo "**IR VERIFY FAILED** ($IR_FAILED)") -- \`ir-verify.txt\` |"
   fi
   if [ "$NORM_CHANGED" -eq 0 ] && [ "$RAW_CHANGED" -gt 0 ]; then
      echo
      echo "**Output is semantically unchanged.** All $RAW_CHANGED raw-hash moves are shifted \`// File.cpp(line:col)\`"
      echo "provenance comments, which the \`fw::\` writer stamps per line -- see the header of scripts/sweep.sh."
   fi
   echo
   echo "Compile-only gate: this says nothing about *results*. Wrong row counts and non-termination"
   echo "have both passed a sweep like this before."
   if [ "$BUILDTYPE" != Release ]; then
      echo
      echo "> Timings above are from a **$BUILDTYPE** build and are not comparable with a Release sweep."
      echo "> Pass/fail is unaffected by build type; only the seconds are."
   fi
   # Status changes against the baseline, per query; only rows that both artifacts carry.
   if [ -n "$BASELINE" ] && [ -f "$BASELINE/results.tsv" ]; then
      join -t $'\t' <(tail -n +2 "$BASELINE/results.tsv" | cut -f1,2 | sort) <(tail -n +2 "$OUT/results.tsv" | cut -f1,2 | sort) \
         | awk -F'\t' '$2 != $3' > "$OUT/status-changes.tsv"
      if [ -s "$OUT/status-changes.tsv" ]; then
         echo
         echo "## Status changes vs baseline"
         echo
         echo '```'
         awk -F'\t' '{print $2 " -> " $3}' "$OUT/status-changes.tsv" | sort | uniq -c | sort -rn
         echo '```'
         echo
         echo "Per query: \`status-changes.tsv\`."
      fi
   fi
   if [ "$IR_VERIFY" = true ]; then
      echo
      echo "## IR self-checks"
      echo
      echo '```'
      cat "$OUT/ir-verify.txt"
      echo '```'
   fi
   if [ "$((REFUSED + CRASHED))" -gt 0 ]; then
      echo
      echo "## Generation refusals and crashes (message, digits normalized)"
      echo
      echo '```'
      awk -F'\t' '{print $2 ": " $3}' "$GENTSV" | sed -E 's/[0-9]+/N/g' | cut -c1-160 | sort | uniq -c | sort -rn
      echo '```'
   fi
   if [ "$FAIL" -gt 0 ]; then
      echo
      echo "## Failures by emitter (root-cause histogram)"
      echo
      echo '```'
      awk -F'\t' '$2=="FAIL" {print $3}' "$OUT/results.tsv" | sort | uniq -c | sort -rn
      echo '```'
      echo
      echo "## Failures by family"
      echo
      echo '```'
      awk -F'\t' '$2=="FAIL" {print $1}' "$OUT/results.tsv" \
         | sed "s/^query_${MODE}_${FILEFLAGS}_//;s/_[0-9].*$//" | sort | uniq -c | sort -rn
      echo '```'
      echo
      echo "## Distinct first errors"
      echo
      echo '```'
      awk -F'\t' '$2=="FAIL" {print $4}' "$OUT/results.tsv" | cut -c1-70 | sort | uniq -c | sort -rn | head -20
      echo '```'
   fi
} > "$OUT/summary.md"

# ---------------------------------------------------------------------------------------------------
# 6. Restore the byproducts benchAll rewrote. They are regenerated output, never part of a fix.
if [ "$KEEP_BYPRODUCTS" != true ]; then
   git checkout -- $BYPRODUCTS 2>/dev/null || true
   # Tracked generated files are restored too; their hashes are already in the artifact.
   TRACKED=$(git ls-files -- "$PATTERN*.cpp")
   [ -z "$TRACKED" ] || git checkout -- $TRACKED 2>/dev/null || true
fi
# `latest` is the newest run of any mode; the per-mode links are the ones to follow, since the modes differ sharply.
# Only an unfiltered run may become `latest*`: `--baseline sweeps/latest-<mode>` reads those links, and a filtered run
# would make the next full run's baseline a small subset.
if [ "$FILTER" = '.*' ]; then
   ln -sfn "$(basename "$OUT")" "$OUTROOT/latest"
   case "$FLAGS" in
      *l*) ln -sfn "$(basename "$OUT")" "$OUTROOT/latest-lazy" ;;
      *h*) ln -sfn "$(basename "$OUT")" "$OUTROOT/latest-htv" ;;
      *)   ln -sfn "$(basename "$OUT")" "$OUTROOT/latest-none" ;;
   esac
else
   echo "note: filtered run -- sweeps/latest* left unchanged" >&2
fi

step "$PASS / $TOTAL pass, $FAIL fail, $REFUSED refused, $CRASHED crashed, $NOPLAN no plan"
echo "artifact: $OUT"
echo "summary : $OUT/summary.md   (also $OUTROOT/latest/summary.md)"
if [ "$STRICT_IDENTITY" = true ] && [ "$NORM_CHANGED" -ne 0 ]; then
   echo >&2
   echo "STRICT IDENTITY VIOLATED: $NORM_CHANGED file(s) changed semantically (first 20):" >&2
   head -20 "$OUT/changed-normalized.txt" >&2
   exit 1
fi
if [ "$IR_VERIFY" = true ] && [ "$IR_FAILED" -ne 0 ]; then
   echo >&2
   echo "IR VERIFY FAILED: $IR_FAILED check(s) -- see $OUT/ir-verify.txt and $OUT/generate.log" >&2
   exit 1
fi
if [ "$STRICT_IDENTITY" = true ]; then
   echo "strict identity: OK -- 0 of $(wc -l < "$OUT/hashes.tsv") files changed semantically ($RAW_CHANGED raw moves were provenance only)"
fi
[ "$((FAIL + REFUSED + CRASHED))" -eq 0 ]
