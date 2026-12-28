#!/usr/bin/env python3
"""Structure-first outline of a generated factDB/gen/query/*.cpp file.

These files are 2,500-4,700+ lines of extremely regular, mechanically-named boilerplate:
one struct per FactorizedTable<N>/FactorizedIterator<N>, one member function per generator visitor. This
prints just the table of contents -- struct/class headers, function *signatures* (bodies stripped), the
trailing `// File.hpp(line:col)` provenance comment on every kept line, and any standalone comment lines
(embedded graphviz blocks, "not generated yet" notes) -- instead of the full file.

Deliberately a text-level tool, not built on Clang: Clang's AST pretty-printers (-ast-print) don't preserve
source comments, and the provenance comments are the entire point of keeping a line.

    scripts/outline-generated.py factDB/gen/query/query_..._foo.cpp
"""
import re
import sys

STRUCT_RE = re.compile(r"^\s*(template\s*<[^>]*>\s*)?(struct|class)\s+\w+")
FUNC_RE = re.compile(r"^\s*[\w:&*<>,\s\[\]]+\([^;{]*\)\s*(const)?\s*(noexcept)?\s*\{")
CONTROL_FLOW_RE = re.compile(r"^\s*(if|for|while|switch|catch|else)\b")
CLOSE_RE = re.compile(r"^\s*\};?\s*$")
TOPLEVEL_RE = re.compile(r"^\s*(#include\b|namespace\b|using\s+namespace\b)")


def mask_line(line: str, state: str) -> tuple[str, str]:
    """Return (code_part, end_state): code_part has comment/string/char content blanked to spaces."""
    out = []
    i = 0
    n = len(line)
    while i < n:
        c = line[i]
        if state == "block_comment":
            if line[i : i + 2] == "*/":
                out.append("  ")
                i += 2
                state = "code"
                continue
            out.append(" ")
            i += 1
            continue
        if state == "line_comment":
            out.append(" ")
            i += 1
            continue
        if state == "string":
            out.append(" ")
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == '"':
                state = "code"
            i += 1
            continue
        if state == "char":
            out.append(" ")
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "'":
                state = "code"
            i += 1
            continue
        # state == "code"
        if line[i : i + 2] == "/*":
            out.append("  ")
            i += 2
            state = "block_comment"
            continue
        if line[i : i + 2] == "//":
            out.append(" " * (n - i))
            state = "line_comment"
            break
        if c == '"':
            out.append(" ")
            state = "string"
            i += 1
            continue
        if c == "'":
            out.append(" ")
            state = "char"
            i += 1
            continue
        out.append(c)
        i += 1
    end_state = "code" if state == "line_comment" else state
    return "".join(out), end_state


def outline(path: str) -> None:
    with open(path) as f:
        lines = f.readlines()

    state = "code"
    depth = 0
    skip_to_depth = None
    kept = 0

    for line in lines:
        code_part, state = mask_line(line.rstrip("\n"), state)
        opens = code_part.count("{")
        closes = code_part.count("}")
        is_blank_in_code = code_part.strip() == ""

        if skip_to_depth is not None:
            depth += opens - closes
            if depth <= skip_to_depth:
                skip_to_depth = None
            continue

        stripped_code = code_part.rstrip()
        if STRUCT_RE.match(code_part):
            print(line.rstrip("\n"))
            kept += 1
            depth += opens - closes
        elif (
            FUNC_RE.match(code_part)
            and not CONTROL_FLOW_RE.match(code_part)
            and opens
        ):
            print(line.rstrip("\n"))
            kept += 1
            if depth + opens - closes != depth:  # multi-line body
                skip_to_depth = depth
            depth += opens - closes
        elif CLOSE_RE.match(code_part):
            print(line.rstrip("\n"))
            kept += 1
            depth += opens - closes
        elif TOPLEVEL_RE.match(code_part):
            print(line.rstrip("\n"))
            kept += 1
        elif is_blank_in_code and line.strip():
            # entire line is comment/whitespace (e.g. inside an embedded graphviz block, or a
            # standalone "// not generated yet" note) -- keep it verbatim, it's rare and meaningful.
            print(line.rstrip("\n"))
            kept += 1
            depth += opens - closes
        else:
            depth += opens - closes

    print(f"\n-- {kept} lines kept of {len(lines)} total ({100 * kept // max(len(lines), 1)}%) --", file=sys.stderr)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <generated-file>", file=sys.stderr)
        sys.exit(2)
    outline(sys.argv[1])
