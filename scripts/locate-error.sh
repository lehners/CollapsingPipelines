#!/usr/bin/env bash
# Given a line in a generated factDB/gen/query/*.cpp file (typically a compiler error or assertion
# location), print:
#   1. the generator source line that produced it, via the trailing `// File.hpp(line:col)` provenance
#      comment (the fw:: writer stamps one on every generated line) -- resolved by searching the repo, since provenance comments name a
#      bare filename with no directory and can point into factDB/newftree/{generator,ir,gen}/ or
#      factDB/algebra/visitors/.
#   2. the nearest embedded graphviz comment block above the target line in the *generated* file, showing
#      the actual tree shape/ids being built -- read it before the generator source.
#
#   scripts/locate-error.sh factDB/gen/query/query_..._foo.cpp 1799
#
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1

if [ $# -ne 2 ]; then
   echo "usage: $0 <generated-file> <line>" >&2
   exit 2
fi

FILE=$1
LINE=$2

if [ ! -f "$FILE" ]; then
   echo "no such file: $FILE" >&2
   exit 1
fi

TARGET=$(sed -n "${LINE}p" "$FILE")
if [ -z "$TARGET" ]; then
   echo "line $LINE not found in $FILE" >&2
   exit 1
fi

echo "=== target line $LINE ==="
echo "$TARGET"
echo

PROV=$(grep -oE '// [A-Za-z_.]+\.(hpp|cpp)\([0-9]+:[0-9]+\)' <<<"$TARGET" | tail -1)
if [ -z "$PROV" ]; then
   echo "(no provenance comment on this line -- try a nearby line; this may be hand-written pipeline"
   echo " code, not generator output)"
else
   GENFILE=$(sed -E 's#// ([A-Za-z_.]+\.(hpp|cpp))\([0-9]+:[0-9]+\)#\1#' <<<"$PROV")
   GENLINE=$(sed -E 's#.*\(([0-9]+):[0-9]+\).*#\1#' <<<"$PROV")
   echo "=== provenance: $GENFILE:$GENLINE ==="
   MATCH=$(find factDB -name "$GENFILE" -not -path "factDB/gen/*" | head -1)
   if [ -z "$MATCH" ]; then
      echo "(could not locate $GENFILE under factDB/ -- it may live elsewhere, search manually)"
   else
      echo "$MATCH"
      START=$((GENLINE > 3 ? GENLINE - 3 : 1))
      END=$((GENLINE + 3))
      sed -n "${START},${END}p" "$MATCH" | nl -ba -v "$START"
   fi
fi
echo

echo "=== nearest graphviz block above line $LINE in $FILE ==="
GSTART=$(head -n "$LINE" "$FILE" | grep -n 'digraph structs' | tail -1 | cut -d: -f1)
if [ -z "$GSTART" ]; then
   echo "(no graphviz comment found above this line)"
else
   OPEN=$(head -n "$GSTART" "$FILE" | grep -n '/\*' | tail -1 | cut -d: -f1)
   [ -z "$OPEN" ] && OPEN=$GSTART
   CLOSE=$(tail -n +"$OPEN" "$FILE" | grep -n '\*/' | head -1 | cut -d: -f1)
   if [ -z "$CLOSE" ]; then
      sed -n "${OPEN},$((OPEN + 10))p" "$FILE"
   else
      END=$((OPEN + CLOSE - 1))
      sed -n "${OPEN},${END}p" "$FILE"
   fi
fi
