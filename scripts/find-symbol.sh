#!/usr/bin/env bash
# clang-query wrapper: find where a symbol is declared and every place it's called, using this
# project's own compile_commands.json for exact, semantic (not textual) resolution -- correctly
# resolves overloads, unlike grep. Scoped by default to the static generator/IR/gen source
# (factDB/newftree/{generator,ir,gen}/), not the ephemeral, regenerated factDB/gen/query/ output,
# where a symbol lookup adds little over what's already in the one file at hand.
#
#   scripts/find-symbol.sh translate
#   scripts/find-symbol.sh translate factDB/newftree/gen/GenView.cpp   # scope to specific file(s)
#
# Requires clang-tools (clang-query-21).
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1

if [ $# -lt 1 ]; then
   echo "usage: $0 <symbol-name> [file...]" >&2
   exit 2
fi
NAME=$1
shift

BUILD=cmake-build-debug
if [ ! -f "$BUILD/compile_commands.json" ]; then
   echo "no $BUILD/compile_commands.json -- build first (cmake --build $BUILD --target benchAll)" >&2
   exit 1
fi

if [ $# -gt 0 ]; then
   FILES=("$@")
else
   mapfile -t FILES < <(python3 -c "
import json
data = json.load(open('$BUILD/compile_commands.json'))
for e in data:
    f = e['file']
    if any(d in f for d in ('factDB/newftree/generator/', 'factDB/newftree/ir/', 'factDB/newftree/gen/')):
        print(f)
")
fi

if [ ${#FILES[@]} -eq 0 ]; then
   echo "no source files found to search" >&2
   exit 1
fi

run_query() {
   clang-query-21 -p "$BUILD" -c "$1" "${FILES[@]}" 2>/dev/null \
      | grep -oE '/[^ ]+:[0-9]+:[0-9]+: note: "root" binds here' \
      | sed -E 's/: note:.*//' \
      | sed "s#$(pwd)/##" \
      | sort -u -t: -k1,1 -k2,2n
}

print_hits() {
   local hits=$1
   if [ -z "$hits" ]; then
      echo "(none found)"
      return
   fi
   while IFS=: read -r file line _col; do
      echo "$file:$line"
      sed -n "${line}p" "$file" | sed 's/^[[:space:]]*/    /'
   done <<<"$hits"
}

echo "=== declared: $NAME ==="
print_hits "$(run_query "match functionDecl(hasName(\"$NAME\"))")"

echo
echo "=== called from ==="
print_hits "$(run_query "match callExpr(callee(functionDecl(hasName(\"$NAME\"))))")"
