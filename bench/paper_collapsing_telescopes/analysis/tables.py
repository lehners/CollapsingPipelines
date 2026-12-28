"""The two tables of the evaluation, as LaTeX tabular bodies.

eval_tab_overview.tex: per system, count(*) and full-output (-o) time (sum, speedup over Flat) and count(*) memory
    (sum, max, blow-ups). Bold: the best value of a column among our strategies as printed (highest speedup, else
    lowest; ties all bold); the competitors, below a rule, never take bold. They have no full-output or memory numbers.
eval_tab_families.tex: per query group, geo-mean factors baseline / contender: TC's speedup and memory reduction over
    Flat, TC's speedup over Eager, and Umbra's / Umbra L&E's speedup over Flat. Each factor is printed as \\hm{v}, a
    LaTeX macro for a heat-map cell (shaded by log v).
"""
from paper_numbers import geo
from queries import split_by_expansion
from rundata import GiB

FAMILIES = ["dblp", "epinions", "hetio", "job", "watdiv", "yago"]

# (row label, count(*) system, full-output system); our strategies first, then the competitors
OURS = [("Flat", "F", "Fo"), ("Eager", "E", "Eo"), ("Index Views", "IV", "IVo"), ("Telescoping", "T", "To"),
        ("\\quad $+$ Collapsing", "TC", "TCo")]
COMPETITORS = [("Umbra", "umbra_le"), ("Umbra L\\&E", "umbra_le_official"), ("DuckDB", "duckdb")]


def fmt(x, d=2, bold=False):
    if x is None:
        return "--"
    s = f"{x:.{d}f}"
    return f"\\textbf{{{s}}}" if bold else s


# --- overview --------------------------------------------------------------------------------------------------------

DIGITS = [1, 2, 1, 2, 0, 2, 0]          # count sum, count speedup, -o sum, -o speedup, mem sum, mem max, blow-ups
HIGHER_IS_BETTER = {1, 3}               # the speedup columns


def _overview_row(run, q, c, o):
    """[count sum [s], count speedup, -o sum [s], -o speedup, mem sum [GiB], mem max [GiB], blow-ups]; None = not
    measured. Speedup = geo mean of Flat / system."""
    t, m = run.time, run.mem
    ct, f = t[("count", c)], t[("count", "F")]
    assert sorted(ct) == q, c
    row = [sum(ct.values()), geo([f[x] / ct[x] for x in q]), None, None, None, None, None]
    if o:
        ot, fo = t[("output", o)], t[("output", "Fo")]
        row[2:4] = [sum(ot.values()), geo([fo[x] / ot[x] for x in q])]
    if o:                               # our strategies: count(*) memory on every query
        mm, mf = m[("count", c)], m[("count", "F")]
        row[4:7] = [sum(mm.values()) / GiB, max(mm.values()) / GiB, sum(mm[x] >= 4 * mf[x] and mm[x] >= GiB for x in q)]
    return row


def overview(run, header):
    q = sorted(run.time[("count", "F")])
    ours = [(name, _overview_row(run, q, c, o)) for name, c, o in OURS]
    comps = [(name, _overview_row(run, q, c, None)) for name, c in COMPETITORS if run.has("count", c)]
    bests = []
    for i, d in enumerate(DIGITS):
        col = [round(v[i], d) for _, v in ours if v[i] is not None]
        bests.append(max(col) if i in HIGHER_IS_BETTER else min(col))
    line = lambda name, v, bold: f"{name} & " + " & ".join(
        fmt(x, d, bold and x is not None and round(x, d) == b) for x, d, b in zip(v, DIGITS, bests)) + " \\\\"
    tex = [header,
           "% bold: best value per column (highest speedup, else lowest); indented rows add or remove one mechanism of the row above",
           "\\begin{tabular}{@{}l@{\\hspace{4pt}}rr@{\\hspace{6pt}}rr@{\\hspace{6pt}}rrr@{}}",
           "\\toprule",
           " & \\multicolumn{4}{c}{time} & \\multicolumn{3}{c}{memory [GiB]} \\\\",
           "\\cmidrule(lr){2-5}\\cmidrule(l){6-8}",
           " & \\multicolumn{2}{c}{\\texttt{count(*)}} & \\multicolumn{2}{c}{full output} & & & \\\\",
           "\\cmidrule(lr){2-3}\\cmidrule(lr){4-5}",
           " & sum [s] & speedup & sum [s] & speedup & sum & max & blow-ups \\\\",
           "\\midrule"]
    tex += [line(name, v, True) for name, v in ours]
    tex += ["\\midrule"] + [line(name, v, False) for name, v in comps]
    tex += ["\\bottomrule", "\\end{tabular}"]
    return "\n".join(tex) + "\n"


# --- families --------------------------------------------------------------------------------------------------------

def hm(x):
    """A heat-map cell for the factor x = baseline / contender (geo mean; above 1: the contender is better): 2 decimals
    below 10, else 1."""
    return f"\\hm{{{fmt(x, 2 if x < 10 else 1)}}}"


def _ce_groups(q):
    """[(label, queries) or None for a rule]: the families | acyclic, cyclic | shrinking, expanding | all."""
    shr, exp = split_by_expansion(q)
    return ([(f, [x for x in q if x.startswith(f + "_")]) for f in FAMILIES] +
            [None, ("acyclic", [x for x in q if "_cyclic_" not in x]), ("cyclic", [x for x in q if "_cyclic_" in x]),
             None, ("shrinking", shr), ("expanding", exp), None, ("all", q)])


def families(run, header):
    t, m = run.time, run.mem
    q = sorted(t[("count", "F")])
    _, exp = split_by_expansion(q)
    exp = set(exp)
    tc, f, e, u = t[("count", "TC")], t[("count", "F")], t[("count", "E")], t[("count", "umbra_le")]
    le = t.get(("count", "umbra_le_official"))
    mtc, mf = m[("count", "TC")], m[("count", "F")]
    lines = []
    for grp in _ce_groups(q):
        if grp is None:
            lines.append("\\midrule")
            continue
        name, qs = grp
        share = f"{100 * sum(x in exp for x in qs) / len(qs):.0f}\\,\\%"
        cells = [hm(geo([f[x] / tc[x] for x in qs])), hm(geo([mf[x] / mtc[x] for x in qs])),
                 hm(geo([e[x] / tc[x] for x in qs])), hm(geo([f[x] / u[x] for x in qs]))]
        if le:
            cells.append(hm(geo([f[x] / le[x] for x in qs])))
        lines.append(f"{name} & {len(qs)} & {share} & " + " & ".join(cells) + " \\\\")
    lines += ["\\midrule", _ssb_row(run, le is not None)]
    if le:
        head = [" & & & \\multicolumn{3}{c}{Telescoping + Collapsing} & Umbra & Umbra L\\&E \\\\",
                "\\cmidrule(lr){4-6}\\cmidrule(l){7-8}",
                " & & & \\multicolumn{2}{c}{over Flat} & over Eager & \\multicolumn{2}{c}{over Flat} \\\\",
                "\\cmidrule(lr){4-5}\\cmidrule(lr){6-6}\\cmidrule(l){7-8}",
                " & $n$ & expanding & speedup & \\shortstack[r]{memory\\\\reduction} & speedup & speedup & speedup \\\\"]
    else:
        head = [" & & & \\multicolumn{3}{c}{Telescoping + Collapsing} & Umbra \\\\",
                "\\cmidrule(lr){4-6}\\cmidrule(l){7-7}",
                " & & & \\multicolumn{2}{c}{over Flat} & over Eager & over Flat \\\\",
                "\\cmidrule(lr){4-5}\\cmidrule(lr){6-6}\\cmidrule(l){7-7}",
                " & $n$ & expanding & speedup & \\shortstack[r]{memory\\\\reduction} & speedup & speedup \\\\"]
    tex = [header,
           "% speedup / memory reduction = baseline / contender (geo mean); \\hm{v}: v$\\times$ in a cell shaded by log v (blue > 1, orange < 1)",
           "\\begin{tabular}{@{}lrrrrrr" + ("r" if le else "") + "@{}}", "\\toprule"] + head + ["\\midrule"] + lines + \
          ["\\bottomrule", "\\end{tabular}"]
    return "\n".join(tex) + "\n"


def _ssb_row(run, with_le):
    """SSB SF10. Expanding share 0 % by construction: every SSB query joins lineorder with dimension tables on foreign
    keys, so its result is at most |lineorder| (largest SF10 result 2,199,936 for q3.1, against 59,986,052 lineorder
    rows). The Umbra L&E cell is -- if the run did not measure it on SSB."""
    t, m = run.time, run.mem
    s = list(t[("ssb", "F")])
    st, sm = (lambda c: t[("ssb", c)]), (lambda c: m[("ssb", c)])
    cells = [hm(geo([st("F")[x] / st("TC")[x] for x in s])), hm(geo([sm("F")[x] / sm("TC")[x] for x in s])),
             hm(geo([st("E")[x] / st("TC")[x] for x in s])), hm(geo([st("F")[x] / st("umbra_le")[x] for x in s]))]
    if with_le:
        le = t.get(("ssb", "umbra_le_official"))
        cells.append(hm(geo([st("F")[x] / le[x] for x in s])) if le else "--")
    return f"SSB SF10 & {len(s)} & 0\\,\\% & " + " & ".join(cells) + " \\\\"
