#!/bin/bash
# run-family.sh <exe> <execmode> <flags> <family-regex> <out> [--timeout 1800] [--warmups 5] [--runs 10] [-- <benchAll args>]
#
# Runs one CE family (`-f <family-regex>`) in one benchAll process, as bench/scripts/ce.sh does for timing, with the
# rules of the frozen paper run: no memory cap, a time limit per QUERY (all its warmups and runs together), and a query
# that fails is recorded once and never retried.
#
# - Watchdog: the output's last `queryname: <q>` line marks the running query. When one query runs longer than
#   --timeout seconds, the process is killed and <q> is recorded as `exit: 124`.
# - A process that dies (out of memory: 137; result-size mismatch, "Result size mismatches expected": 134; any other
#   crash) is recorded for the query it was in, with its exit code.
# - Then the family is started again without the queries that are done (a complete block, i.e. an `[s] execution:`
#   line) or failed, through a negative lookahead in front of the family regex, so no query is timed twice.
# - <out> gets the process output, as ce.sh writes it (bench/py/parse_raws.py reads it), plus one `paper-run: <q> exit
#   <rc> wall <s>` line per failed query. <out>.status.tsv: query, exit, wall seconds of the failed queries.
# Resumable: started again with the same <out>, it skips what <out> already holds.
# Env: PAPER_RUN_SCHEMA (default ce; e.g. ssb_sf10) is benchAll's schema argument. PAPER_RUN_MEM caps each benchAll process (dry runs on a small machine only), PAPER_RUN_POLL the watchdog period.
set -u
EXE=$1 EMODE=$2 FLAGS=$3 FAMILY=$4 OUT=$5; shift 5
TIMEOUT=1800 WARMUPS=5 RUNS=10 EXTRA=()
while [ $# -gt 0 ]; do
   case $1 in
      --timeout) TIMEOUT=$2; shift 2 ;;
      --warmups) WARMUPS=$2; shift 2 ;;
      --runs) RUNS=$2; shift 2 ;;
      --) shift; EXTRA=("$@"); break ;;
      *) echo "run-family.sh: unknown argument $1" >&2; exit 2 ;;
   esac
done
# benchAll's command line takes any argument containing `=` for a long option (factDB/util/CommandLine.cpp), so a
# `-f(?=...)` filter is silently dropped and the whole corpus runs. The family regex must not contain `=`; the skip
# list added below uses only `(?!` and `(?:`.
case $FAMILY in *=*) echo "run-family.sh: the family regex must not contain '=' (benchAll would ignore -f): $FAMILY" >&2; exit 2 ;; esac
touch "$OUT" "$OUT.status.tsv"
POLL=${PAPER_RUN_POLL:-5}

# Queries of <out> with a complete block, and the ones recorded as failed.
finished() {
   awk '/^queryname: /{q=$2} /\[s\] execution:/{if (q != "") print q; q=""}' "$OUT"
   cut -f1 "$OUT.status.tsv"
}

while true; do
   SKIP=$(finished | sort -u | paste -sd'|')
   FILTER=$FAMILY
   [ -n "$SKIP" ] && FILTER="(?!(?:$SKIP)\$)$FAMILY"
   PART=$OUT.part
   : > "$PART"
   # Own scope (and process group): an out-of-memory kill stops that scope only, never the shell running this loop or
   # the terminal around it (systemd stops a whole unit on an OOM kill in it). PAPER_RUN_MEM (e.g. 16G) caps it, for
   # local dry runs only; the paper run sets no cap.
   systemd-run --user --scope -q ${PAPER_RUN_MEM:+-p MemoryMax=$PAPER_RUN_MEM -p MemorySwapMax=0} setsid "$EXE" "${PAPER_RUN_SCHEMA:-ce}" -m"$EMODE"Pregen -"$FLAGS" -w"$WARMUPS" -r"$RUNS" "-f$FILTER" "${EXTRA[@]}" > "$PART" 2>&1 &
   PID=$!
   CUR= SINCE=$(date +%s) KILLED=
   while kill -0 "$PID" 2>/dev/null; do
      sleep "$POLL"
      Q=$(grep '^queryname: ' "$PART" | tail -1 | cut -d' ' -f2)
      if [ "$Q" != "$CUR" ]; then CUR=$Q; SINCE=$(date +%s); fi
      if [ -n "$CUR" ] && [ $(( $(date +%s) - SINCE )) -gt "$TIMEOUT" ]; then
         KILLED=$CUR
         kill -KILL -- -"$PID" 2>/dev/null
         break
      fi
   done
   wait "$PID" 2>/dev/null; RC=$?
   cat "$PART" >> "$OUT"
   Q=$(grep '^queryname: ' "$PART" | tail -1 | cut -d' ' -f2)
   # Did the last query finish? Then the process ended after it (normal end, or a failure outside any query).
   LASTDONE=$(awk '/^queryname: /{q=$2; d=0} /\[s\] execution:/{d=1} END{print d}' "$PART")
   rm -f "$PART"
   if [ -n "$KILLED" ]; then
      WALL=$(( $(date +%s) - SINCE ))
      if cut -f1 "$OUT.status.tsv" | grep -qxF "$KILLED"; then
         echo "paper-run: $KILLED timed out again although excluded; skip filter not effective, family stopped" >> "$OUT"
         exit 3
      fi
      echo "paper-run: $KILLED exit 124 wall $WALL (timeout ${TIMEOUT}s)" >> "$OUT"
      printf '%s\t124\t%s\n' "$KILLED" "$WALL" >> "$OUT.status.tsv"
      continue
   fi
   [ "$RC" = 0 ] && break
   if [ -z "$Q" ] || [ "$LASTDONE" = 1 ]; then
      echo "paper-run: process exit $RC outside a query (last: ${Q:-none}); family stopped" >> "$OUT"
      exit "$RC"
   fi
   WALL=$(( $(date +%s) - SINCE ))
   # A query recorded as failed must not run again: if it does, the skip filter did not work -- stop, do not loop.
   if cut -f1 "$OUT.status.tsv" | grep -qxF "$Q"; then
      echo "paper-run: $Q failed again (exit $RC) although excluded; skip filter not effective, family stopped" >> "$OUT"
      exit 3
   fi
   echo "paper-run: $Q exit $RC wall $WALL" >> "$OUT"
   printf '%s\t%s\t%s\n' "$Q" "$RC" "$WALL" >> "$OUT.status.tsv"
done
exit 0
