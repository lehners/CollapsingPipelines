"""Every number of the paper's evaluation text as a LaTeX macro `\\ev<Name>`.

Two files: eval_text_values.tex (the prose) and eval_ladder_values.tex (the ablation figure). Conventions:
  - Query set: all 2601 CE count(*) queries unless the comment names another set.
  - Shrinking / expanding: result size < / >= the sum of the input rows (queries.split_by_expansion).
  - Spd<X> / SpdA over B: geometric mean over the queries of time(baseline) / time(contender), i.e. a speedup (> 1 =
    the contender is faster). MemRed: the same for memory (a reduction factor). The geo mean of the inverse ratio is
    the exact reciprocal.
  - Time<X>, MemSum<X>: plain sums over the queries [s], [GiB]; Mem<X>, MemMax: the largest single query [GiB].
  - Pct<X>: a percentage, Ratio<X>: the quotient of two sums.
  - Memory: peak RSS - RSS at query start, one process per query. Blow-up: a query whose memory is >= 1 GiB and >= 4x
    Flat's.
System tags: F Flat, E Eager, IV Index Views, T Telescoping, TC Telescoping + Collapsing, EC / IVC Eager / Index
Views + Collapsing, *nc / TCm without count caching, *o full output (-o), umbra_le Umbra (default configuration),
umbra_le_official Umbra L&E (lookup & expand), umbra_le_denseht Umbra L&E's dense hash table without lookup & expand;
Tu Fu IVou Tou the unchained hash table (phase ucount); SYA Shredded Yannakakis, DF its binary-join plan in DataFusion
(phase sya).
"""
import math
import statistics

from queries import expected_sizes, input_rows, split_by_expansion
from rundata import GiB


def geo(xs):
    return math.exp(sum(map(math.log, xs)) / len(xs))


def g(num, den, qs):
    """Geometric mean of num[q] / den[q] over qs."""
    return geo([num[q] / den[q] for q in qs])


def total(d, qs):
    return sum(d[q] for q in qs)


def blow_ups(mem, flat, qs):
    return sum(mem[q] >= GiB and mem[q] >= 4 * flat[q] for q in qs)


class Values:
    """Collects (name, value, format, description) in order; `tex()` renders each as `\\def\\ev<name>{value}`
    followed by its description as a LaTeX comment."""

    def __init__(self):
        self.items = []

    def __setitem__(self, name, value_format_descr):
        value, fmt, descr = value_format_descr
        self.items.append((name, value, fmt, descr))

    def tex(self, header):
        return "\n".join([header] + [f"\\def\\ev{n}{{{format(v, f)}}}% {d}" for n, v, f, d in self.items]) + "\n"


# --- eval_text_values.tex --------------------------------------------------------------------------------------------

def text_values(run, cells):
    """All prose macros, section by section. Every value carries a description, written as a comment after its macro."""
    t, m = run.time, run.mem
    T, O, M = (lambda c: t[("count", c)]), (lambda c: t[("output", c)]), (lambda c: m[("count", c)])
    q = sorted(T("F"))
    shr, exp = split_by_expansion(q)
    ir, ex = input_rows(), expected_sizes()
    cl = run.chain_lists()
    refs, norefs = [x for x in q if cl[x] > 0], [x for x in q if cl[x] == 0]
    v = Values()
    _setup(v, q, shr, exp)
    _micro(v, cells)
    _ce_speed(v, run, T, q, shr, exp)
    _ce_memory(v, T, M, q, shr, exp)
    _competitors(v, run, T, q, shr, exp, ir, ex)
    _ssb(v, run)
    _ablation(v, run, T, M, q, refs, norefs)
    _full_output(v, run, O, m, q, exp, refs, norefs, ir, ex)
    _examples(v, run, T, O, M, q)
    _unchained(v, run, T)
    _sya(v, run, T, q)
    return v


def _setup(v, q, shr, exp):
    v["NQ"] = (len(q), "d", "number of CE count(*) queries")
    v["NShr"] = (len(shr), "d", "number of shrinking CE queries (result size < input rows)")
    v["NExp"] = (len(exp), "d", "number of expanding CE queries (result size >= input rows)")
    v["ShareExp"] = (100 * len(exp) / len(q), ".0f", "share of expanding CE queries [%]")


def _micro(v, cells):
    """Microbenchmark (chainsUniform). Panels (a) right-deep top-inserts, (b) top-inserts with a breaker, (d) a
    bottom-insert; d = tuples per key. Letters are figures.PANELS keys: the paper shows (a), (b), (d) and prints data
    panel (d) as row (c); data panel (c) is not in the paper."""
    tmb, mmb = cells["b"]
    v["MicroMemTB"] = (max(mmb["T"].values()), ".1f",
                       "microbenchmark panel (b): Telescoping's largest memory over all d [GiB]")
    d0 = min(cells["a"][0]["F"])
    v["MicroDOne"] = (d0, "d", "microbenchmark: the smallest d (tuples per key), panel (a)")
    # Flat's largest lead at the smallest d over any factorized strategy, data panels (a), (b), (d): time(strategy) / time(Flat)
    v["MicroMaxSpdFAtDOne"] = (
        max(cells[p][0][s][d0] / cells[p][0]["F"][d0] for p in "abd" for s in cells[p][0] if s != "F"), ".1f",
        "microbenchmark at the smallest d, rows (a)-(c) of the paper's figure: Flat's largest lead, the largest time(strategy) / "
        "time(Flat) of any factorized strategy")
    # the first d at which TC is faster than Flat, top-insert panel (b) and bottom-insert data panel (d)
    for p, n, what in (("b", "Top", "panel (b), top-inserts"), ("d", "Bottom", "row (c) of the paper's figure (data panel d), bottom-insert")):
        tm = cells[p][0]
        v[f"MicroTCOvertakes{n}"] = (min((x for x in sorted(tm["F"]) if tm["TC"][x] < tm["F"][x]), default=0), "d",
                                     f"microbenchmark {what}: the smallest d at which TC is faster than Flat "
                                     f"(0: never)")


def _ce_speed(v, run, T, q, shr, exp):
    """CE count(*) time: each strategy over Flat, split by expansion."""
    for c, n in (("E", "E"), ("IV", "IV"), ("T", "T"), ("TC", "TC"), ("EC", "EC"), ("TCm", "TCm"),
                 ("umbra_le", "Umbra"), ("duckdb", "DuckDB")):
        v[f"Spd{n}"] = (g(T("F"), T(c), q), ".2f", f"speedup of {D[c]} over Flat, geo mean over the CE queries")
    for c in ("IVC", "Enc", "IVnc", "Tnc"):
        if run.has("count", c):
            v[f"Spd{c}"] = (g(T("F"), T(c), q), ".2f", f"speedup of {D[c]} over Flat, geo mean over the CE queries")
    v["SpdTCExp"] = (g(T("F"), T("TC"), exp), ".1f", "speedup of TC over Flat, geo mean over the expanding queries")
    v["SpdTCShr"] = (g(T("F"), T("TC"), shr), ".2f", "speedup of TC over Flat, geo mean over the shrinking queries")
    v["SpdTCoverEExp"] = (g(T("E"), T("TC"), exp), ".1f",
                          "speedup of TC over Eager, geo mean over the expanding queries")
    v["MedSpdTC"] = (statistics.median([T("F")[x] / T("TC")[x] for x in q]), ".2f",
                     "median over the CE queries of time(Flat) / time(TC)")
    v["TimeShrF"] = (total(T("F"), shr), ".1f", "total count(*) time of Flat over the shrinking queries [s]")
    v["TimeShrTC"] = (total(T("TC"), shr), ".1f", "total count(*) time of TC over the shrinking queries [s]")
    v["TimeExpF"] = (total(T("F"), exp), ".1f", "total count(*) time of Flat over the expanding queries [s]")
    v["TimeExpTC"] = (total(T("TC"), exp), ".1f", "total count(*) time of TC over the expanding queries [s]")
    v["NExpSlower"] = (sum(T("TC")[x] > T("F")[x] for x in exp), "d",
                       "number of expanding queries on which TC is slower than Flat")
    v["RatioTimeFTC"] = (total(T("F"), q) / total(T("TC"), q), ".1f", "total count(*) time Flat / TC")
    v["SpdTCmOverE"] = (g(T("E"), T("TCm"), q), ".2f",
                        "speedup of TC without count caching over Eager, geo mean over the CE queries")
    v["NTCmFasterE"] = (sum(T("TCm")[x] < T("E")[x] for x in q), "d",
                        "number of queries on which TC without count caching is faster than Eager")
    # sensitivity: the queries on which some factorized strategy or Flat takes >= 10 ms
    sens = [x for x in q if max(T(c)[x] for c in ("F", "E", "EC", "IV", "T", "TC")) >= 0.010]
    v["NSens"] = (len(sens), "d", "number of queries on which Flat or a factorized strategy (E, EC, IV, T, TC) takes "
                                  ">= 10 ms")
    v["SpdTCSens"] = (g(T("F"), T("TC"), sens), ".2f", "speedup of TC over Flat, geo mean over those >= 10 ms queries")
    # shrinking queries on which Flat takes >= 5 ms: TC over Flat, and TC's largest slowdown among them
    shr5 = [x for x in shr if T("F")[x] >= 0.005]
    worst = max(shr5, key=lambda x: T("TC")[x] / T("F")[x])
    v["NShrFiveMs"] = (len(shr5), "d", "number of shrinking queries on which Flat takes >= 5 ms")
    v["SpdTCShrFiveMs"] = (g(T("F"), T("TC"), shr5), ".2f",
                           "speedup of TC over Flat, geo mean over the shrinking queries on which Flat takes >= 5 ms")
    v["WorstShrSlowTC"] = (T("TC")[worst] / T("F")[worst], ".1f",
                           "TC's largest slowdown time(TC) / time(Flat) among the shrinking queries on which Flat "
                           "takes >= 5 ms")


def _ce_memory(v, T, M, q, shr, exp):
    """CE count(*) memory: TC over Flat, sums, blow-ups."""
    v["MemRedTC"] = (g(M("F"), M("TC"), q), ".2f",
                     "count(*) memory reduction of TC over Flat, geo mean over the CE queries")
    v["MemRedTCExp"] = (g(M("F"), M("TC"), exp), ".2f",
                        "count(*) memory reduction of TC over Flat, geo mean over the expanding queries")
    v["MemRedTCShr"] = (g(M("F"), M("TC"), shr), ".2f",
                        "count(*) memory reduction of TC over Flat, geo mean over the shrinking queries")
    v["MemRedTCoverEExp"] = (g(M("E"), M("TC"), exp), ".2f",
                             "count(*) memory reduction of TC over Eager, geo mean over the expanding queries")
    for c in ("F", "E", "IV", "T", "TC"):
        v[f"MemSum{c}"] = (sum(M(c).values()) / GiB, ".0f",
                           f"total count(*) memory of {D[c]} over the CE queries [GiB]")
        v[f"Blow{c}"] = (blow_ups(M(c), M("F"), q), "d",
                         f"number of blow-ups of {D[c]} (count(*) memory >= 1 GiB and >= 4x Flat's)")
    v["BlowEC"] = (blow_ups(M("EC"), M("F"), M("EC")), "d",
                   "number of blow-ups of Eager + Collapsing, over its measured (bottom-insert) queries")
    v["PctMemShrTCOverF"] = (100 * (total(M("TC"), shr) / total(M("F"), shr) - 1), ".0f",
                             "how much more total count(*) memory TC needs than Flat on the shrinking queries [%]")
    v["PctMemExpTCUnderF"] = (100 * (1 - total(M("TC"), exp) / total(M("F"), exp)), ".0f",
                              "how much less total count(*) memory TC needs than Flat on the expanding queries [%]")


def _competitors(v, run, T, q, shr, exp, ir, ex):
    """Umbra (default configuration), Umbra L&E, DuckDB."""
    v["SpdUmbraShr"] = (g(T("F"), T("umbra_le"), shr), ".2f",
                        "speedup of Umbra over Flat, geo mean over the shrinking queries")
    v["PctTimeUmbraOverF"] = (100 * (total(T("umbra_le"), q) / total(T("F"), q) - 1), ".0f",
                              "how much longer Umbra's total count(*) time is than Flat's [%]")
    v["SpdFOverDuckDB"] = (g(T("duckdb"), T("F"), q), ".1f",
                           "speedup of Flat over DuckDB, geo mean over the CE queries")
    # the two expanding queries on which Umbra loses most time against Flat: their summed times
    two = sorted(exp, key=lambda x: T("umbra_le")[x] - T("F")[x], reverse=True)[:2]
    v["TwoWorstExpTimeUmbra"] = (total(T("umbra_le"), two), ".1f",
                                 "Umbra's summed time on the two expanding queries where it loses most time against "
                                 "Flat [s]")
    v["TwoWorstExpTimeF"] = (total(T("F"), two), ".1f", "Flat's summed time on those two queries [s]")
    if run.has("count", "umbra_le_official"):
        LE = T("umbra_le_official")
        v["SpdUmbraLE"] = (g(T("F"), LE, q), ".2f", "speedup of Umbra L&E over Flat, geo mean over the CE queries")
        v["SpdUmbraLEShr"] = (g(T("F"), LE, shr), ".2f",
                              "speedup of Umbra L&E over Flat, geo mean over the shrinking queries")
        v["SpdUmbraLEExp"] = (g(T("F"), LE, exp), ".2f",
                              "speedup of Umbra L&E over Flat, geo mean over the expanding queries")
        v["PctSpdTCOverUmbraLE"] = (100 * (g(LE, T("TC"), q) - 1), ".0f",
                                    "speedup of TC over Umbra L&E, geo mean over the CE queries, minus 1 to get [%]")
        v["RatioTimeShrTCUmbraLE"] = (total(T("TC"), shr) / total(LE, shr), ".1f",
                                      "total count(*) time TC / Umbra L&E over the shrinking queries")
        big = [x for x in q if ex[x] / ir[x] > 100]                                    # result > 100x the input rows
        v["NResOverHundred"] = (len(big), "d", "number of queries whose result size exceeds 100x their input rows")
        v["SpdTCOverUmbraLEResOverHundred"] = (g(LE, T("TC"), big), ".0f",
                                               "speedup of TC over Umbra L&E, geo mean over the queries whose result "
                                               "size exceeds 100x their input rows")
        v["SpdTCmOverUmbraLEResOverHundred"] = (g(LE, T("TCm"), big), ".0f",
                                                "speedup of TC without count caching over Umbra L&E, geo mean over the "
                                                "queries whose result size exceeds 100x their input rows")
    if run.has("count", "umbra_le_denseht"):
        v["TimeUmbraLEdenseht"] = (total(T("umbra_le_denseht"), q), ".1f",
                                   "total count(*) time of Umbra with the dense hash table, lookup & expand off [s]")
    job = [x for x in q if x.startswith("job")]                                      # the JOB family, total time
    for c, n in (("F", "F"), ("TC", "TC"), ("umbra_le", "Umbra"), ("umbra_le_official", "UmbraLE")):
        if run.has("count", c):
            v[f"JobTime{n}"] = (total(T(c), job), ".1f", f"total count(*) time of {D[c]} on the JOB family [s]")


def _unchained(v, run, T):
    """The unchained hash table (phase ucount, timing only): Telescoping and Flat on it, count(*) and full output; the
    chaining arms are phases count and output of the same run."""
    if not run.has("ucount", "Tu"):
        return
    U = lambda c: run.time[("ucount", c)]
    q = sorted(U("Tu"))
    v["TimeTu"] = (total(U("Tu"), q), ".1f", "unchained hash table: total count(*) time of Telescoping [s]")
    v["TimeFu"] = (total(U("Fu"), q), ".1f", "unchained hash table: total count(*) time of Flat [s]")
    v["RatioTimeFuTu"] = (total(U("Fu"), q) / total(U("Tu"), q), ".1f",
                          "unchained hash table: total count(*) time Flat / Telescoping")
    v["TimeTou"] = (total(U("Tou"), q), ".1f", "unchained hash table: total full-output time of Telescoping [s]")
    v["TimeIVou"] = (total(U("IVou"), q), ".1f", "unchained hash table: total full-output time of Index Views [s]")
    # full output, per query: Telescoping on the chained table (phase output) over the unchained one (> 1 = chained faster)
    v["SpdToOverTou"] = (g(U("Tou"), run.time[("output", "To")], q), ".2f",
                         "full output: speedup of Telescoping on the chaining hash table over the unchained one, geo "
                         "mean (> 1: chaining faster)")


def _sya(v, run, T, q):
    """Shredded Yannakakis (phase sya) against its own binary-join plan in DataFusion, next to TC against Flat: each
    engine's gain over its own flat plan, on the queries both ran (the acyclic CE queries), split by expansion. The two
    engines are not compared directly (single-threaded with Parquet decoding vs. 64 threads, data in memory)."""
    if run.sya is None:
        return
    times = run.sya[0]
    sya, df = times["Yannakakis"], times["BinaryJoin"]
    shared = [x for x in q if x in sya and x in df and x in T("TC")]
    shr, exp = split_by_expansion(shared)
    v["NSYA"] = (len(shared), "d", "number of queries Shredded Yannakakis (both plans) and TC ran")
    v["NSYAExp"] = (len(exp), "d", "number of expanding queries among them")
    for name, qs, what in (("", shared, "those queries"), ("Exp", exp, "the expanding ones of those queries"),
                           ("Shr", shr, "the shrinking ones of those queries")):
        v[f"SpdSYAOverDF{name}"] = (g(df, sya, qs), ".2f",
                                    f"speedup of Shredded Yannakakis over its binary-join plan in DataFusion, geo mean "
                                    f"over {what}")
        v[f"RatioTimeDFSYA{name}"] = (total(df, qs) / total(sya, qs), ".2f",
                                      f"total time binary-join plan / Shredded Yannakakis over {what}")
        v[f"SpdTCOverFSYA{name}"] = (g(T("F"), T("TC"), qs), ".2f", f"speedup of TC over Flat, geo mean over {what}")
        v[f"RatioTimeFTCSYA{name}"] = (total(T("F"), qs) / total(T("TC"), qs), ".2f",
                                       f"total count(*) time Flat / TC over {what}")


def _ssb(v, run):
    """SSB SF10 (13 queries): TC and Umbra over Flat, TC's memory."""
    t, m = run.time, run.mem
    st, sm = (lambda c: t[("ssb", c)]), (lambda c: m[("ssb", c)])
    sq = sorted(st("F"))
    v["SpdTCSSB"] = (g(st("F"), st("TC"), sq), ".2f", "SSB SF10: speedup of TC over Flat, geo mean")
    if run.has("ssb", "umbra_le"):
        v["SpdUmbraSSB"] = (g(st("F"), st("umbra_le"), sq), ".1f", "SSB SF10: speedup of Umbra over Flat, geo mean")
    if run.has("ssb", "umbra_le_official"):
        v["SpdUmbraLESSB"] = (g(st("F"), st("umbra_le_official"), sq), ".1f",
                              "SSB SF10: speedup of Umbra L&E over Flat, geo mean")
    v["MemMaxTCSSBMiB"] = (max(sm("TC").values()) / 2 ** 20, ".0f", "SSB SF10: TC's largest memory of one query [MiB]")
    v["NSSBTCMemBelowF"] = (sum(sm("TC")[x] < sm("F")[x] for x in sq), "d",
                            "SSB SF10: number of queries on which TC needs less memory than Flat")
    v["NSSB"] = (len(sq), "d", "number of SSB SF10 queries")


def _ablation(v, run, T, M, q, refs, norefs):
    """The ablation: Eager -> Index Views -> Telescoping -> + Collapsing, and count caching."""
    v["NBI"] = (len(M("EC")), "d", "number of bottom-insert queries (Eager + Collapsing's measured set)")
    v["PctSpdIVOverE"] = (100 * (g(T("E"), T("IV"), q) - 1), ".0f",
                          "speedup of Index Views over Eager, geo mean over the CE queries, minus 1 to get the number as [%]")
    if run.has("count", "IVC"):
        v["BlowIVC"] = (blow_ups(M("IVC"), M("F"), M("IVC")), "d",
                        "number of blow-ups of Index Views + Collapsing, over its measured (bottom-insert) queries")
    # Eager's blow-ups: the smallest memory reduction of Index Views on them [%]
    blowE = [x for x in q if M("E")[x] >= GiB and M("E")[x] >= 4 * M("F")[x]]
    v["PctMinMemRedIVOverEBlow"] = (100 * min(1 - M("IV")[x] / M("E")[x] for x in blowE), ".0f",
                                    "on Eager's blow-ups: the smallest memory saving of Index Views over Eager, "
                                    "1 - mem(IV) / mem(E) [%]")
    # queries whose generated TC code stores chain references (refs) or not; T / IV on each
    v["NNoRefs"] = (len(norefs), "d", "number of queries whose generated TC code stores no chain references")
    v["NRefs"] = (len(refs), "d", "number of queries whose generated TC code stores chain references")
    for qs, n, what in ((norefs, "NoRefs", "without"), (refs, "Refs", "with")):
        v[f"TIVTime{n}"] = (g(T("T"), T("IV"), qs), ".3f",
                            f"geo mean of time(T) / time(IV) over the queries {what} chain references")
        v[f"TIVMem{n}"] = (g(M("T"), M("IV"), qs), ".3f",
                           f"geo mean of mem(T) / mem(IV) over the queries {what} chain references")
        v[f"TIVTime{n}Pct"] = (100 * abs(g(T("T"), T("IV"), qs) - 1), ".1f",
                               f"|geo mean of time(T) / time(IV) - 1| over the queries {what} chain references [%]")
        v[f"TIVMem{n}Pct"] = (100 * abs(g(M("T"), M("IV"), qs) - 1), ".1f",
                              f"|geo mean of mem(T) / mem(IV) - 1| over the queries {what} chain references [%]")
    v["RatioTimeTIVRefs"] = (total(T("T"), refs) / total(T("IV"), refs), ".2f",
                             "total count(*) time T / IV over the queries with chain references")
    v["RatioMemTIVRefs"] = (total(M("T"), refs) / total(M("IV"), refs), ".2f",
                            "total count(*) memory T / IV over the queries with chain references")
    acyc, cyc = [x for x in q if "_acyclic" in x], [x for x in q if "_cyclic" in x]
    cl = run.chain_lists()
    v["ShareRefsAcyc"] = (100 * sum(cl[x] > 0 for x in acyc) / len(acyc), ".0f",
                          "share of the acyclic queries whose TC code stores chain references [%]")
    v["ShareRefsCyc"] = (100 * sum(cl[x] > 0 for x in cyc) / len(cyc), ".0f",
                         "share of the cyclic queries whose TC code stores chain references [%]")
    # Corollary on linear size: share of queries whose stored freps and hash tables stay linear in the input [%], and
    # of those where only the final pipelines require a node below the root (absent for runs before the engine emits it)
    cc = run.corollary_classes()
    if cc is not None:
        v["ShareLinear"] = (100 * sum(cc[x] == "linear" for x in q) / len(q), ".0f",
                            "share of the queries whose stored f-representations and hash tables stay linear in the "
                            "input (corollary on linear size) [%]")
        v["ShareFinalOnly"] = (100 * sum(cc[x] == "final" for x in q) / len(q), ".0f",
                               "share of the queries where only the final pipelines require a node below the root [%]")
    # Collapsing on the bottom-insert queries: time saved per query [%] and on Eager's / Telescoping's total [%]
    bi = sorted(M("EC"))
    for a, b in (("E", "EC"), ("IV", "IVC"), ("T", "TC")):
        if run.has("count", b):
            v[f"PctColl{a}"] = (100 * (1 - g(T(b), T(a), bi)), ".1f",
                                f"time Collapsing saves on {D[a]} per bottom-insert query, 1 - geo mean of "
                                f"time({b}) / time({a}) [%]")
    v["PctTimeCollE"] = (100 * (total(T("E"), bi) - total(T("EC"), bi)) / total(T("E"), q), ".0f",
                         "time Collapsing saves on Eager's bottom-insert queries, as a share of Eager's total count(*) "
                         "time [%]")
    v["PctTimeCollT"] = (100 * (1 - total(T("TC"), q) / total(T("T"), q)), ".0f",
                         "time Collapsing saves on Telescoping's total count(*) time, 1 - total(TC) / total(T) [%]")
    if run.has("count", "Tnc"):
        v["PctTimeCacheT"] = (100 * (1 - total(T("T"), q) / total(T("Tnc"), q)), ".0f",
                              "time count caching saves on Telescoping's total count(*) time, 1 - total(T) / "
                              "total(Tnc) [%]")
    _bottom_insert_part(v, run)


def _bottom_insert_part(v, run):
    """One bottom-insert pipeline: dblp_acyclic_216_08's part with the largest peak-memory increase under Eager (the
    memory pass, `--peak N` = peak RSS after part N), and the same part's increase under Telescoping [GiB]."""
    query = "dblp_acyclic_216_08"
    pe, pt = run.part_peaks("E", query), run.part_peaks("T", query)
    if sorted(pe) != sorted(pt):
        raise SystemExit(f"{query}: parts differ between E {sorted(pe)} and T {sorted(pt)}")
    grow = lambda pk, n: (pk[n] - pk.get(n - 1, 0)) / GiB
    part = max((n for n in pe if n > 1), key=lambda n: grow(pe, n))
    v["BIPartGrowthE"] = (grow(pe, part), ".1f",
                          f"{query}: peak-memory increase of its part with the largest increase under Eager [GiB]")
    v["BIPartGrowthT"] = (grow(pt, part), ".2f", f"{query}: peak-memory increase of the same part under Telescoping "
                                                 f"[GiB]")
    v["RatioBIPartGrowthET"] = (grow(pe, part) / grow(pt, part), ".0f",
                                f"{query}: that part's peak-memory increase Eager / Telescoping")


def _full_output(v, run, O, m, q, exp, refs, norefs, ir, ex):
    """Full output (-o): every result tuple into a count and a checksum."""
    for c, n in (("Fo", "F"), ("Eo", "E"), ("IVo", "IV"), ("To", "T"), ("TCo", "TC")):
        v[f"OutTime{n}"] = (sum(O(c).values()), ".1f", f"full output: total time of {D[n]} [s]")
    v["OutSlowTC"] = (g(O("TCo"), O("Fo"), q), ".2f", "full output: geo mean of time(TC) / time(Flat) (> 1: TC slower)")
    v["OutSlowTCExp"] = (g(O("TCo"), O("Fo"), exp), ".2f",
                         "full output: geo mean of time(TC) / time(Flat) over the expanding queries (> 1: TC slower)")
    v["OutSumRatioTC"] = (sum(O("TCo").values()) / sum(O("Fo").values()), ".2f", "full output: total time TC / Flat")
    mo, mfo = m[("output", "TCo")], m[("output", "Fo")]
    v["OutMemRedTC"] = (g(mfo, mo, q), ".2f", "full output: memory reduction of TC over Flat, geo mean")
    v["OutMemRedTCExp"] = (g(mfo, mo, exp), ".2f",
                           "full output: memory reduction of TC over Flat, geo mean over the expanding queries")
    v["OutMemMaxTC"] = (max(mo.values()) / GiB, ".2f", "full output: TC's largest memory of one query [GiB]")
    v["OutMemMaxF"] = (max(mfo.values()) / GiB, ".2f", "full output: Flat's largest memory of one query [GiB]")
    v["OutMemSumTC"] = (sum(mo.values()) / GiB, ".0f", "full output: TC's total memory [GiB]")
    v["OutMemSumF"] = (sum(mfo.values()) / GiB, ".0f", "full output: Flat's total memory [GiB]")
    v["RatioOutMemMaxFTC"] = (max(mfo.values()) / max(mo.values()), ".1f",
                              "full output: largest memory of one query Flat / TC")
    # deferred expansion under -o: To vs IVo on queries without / with stored chain references
    v["ToIVoNoRefs"] = (g(O("To"), O("IVo"), norefs), ".3f",
                        "full output: geo mean of time(T) / time(IV) over the queries without chain references")
    rs = [x for x in refs if ex[x] / ir[x] < 1]
    v["RefsShrOutTimeTo"] = (total(O("To"), rs), ".1f",
                             "full output: total time of Telescoping over the shrinking queries with chain references "
                             "[s]")
    v["RefsShrOutTimeIVo"] = (total(O("IVo"), rs), ".1f",
                              "full output: total time of Index Views over the shrinking queries with chain references "
                              "[s]")
    mid = [x for x in refs if 1 <= ex[x] / ir[x] < 100]
    v["RefsMidGapToIVo"] = (total(O("To"), mid) - total(O("IVo"), mid), ".0f",
                            "full output: total time T minus IV over the queries with chain references and expansion "
                            "in [1, 100) [s]")
    v["RefsGapToIVo"] = (total(O("To"), refs) - total(O("IVo"), refs), ".0f",
                         "full output: total time T minus IV over the queries with chain references [s]")


def _examples(v, run, T, O, M, q):
    """Single example queries the text discusses: Qa (count(*) memory), Qb, Qc (time, full output)."""
    qa, qb, qc = "dblp_acyclic_211_00", "dblp_acyclic_218_16", "dblp_acyclic_210_08"
    for c in ("E", "IV", "T", "F"):
        v[f"QaMem{c}"] = (M(c)[qa] / GiB, ".1f", f"Qa ({qa}): count(*) memory of {D[c]} [GiB]")
    for c in ("TCm", "TC", "E"):
        v[f"QbTime{c}"] = (T(c)[qb], ".2f", f"Qb ({qb}): count(*) time of {D[c]} [s]")
    for x, n in ((qb, "Qb"), (qc, "Qc")):
        v[f"{n}OutTimeF"] = (O("Fo")[x], ".1f", f"{n} ({x}): full-output time of Flat [s]")
        v[f"{n}OutTimeTC"] = (O("TCo")[x], ".1f", f"{n} ({x}): full-output time of TC [s]")


# --- eval_ladder_values.tex ------------------------------------------------------------------------------------------

LADDER_NAMES = {"F": "F", "E": "E", "IV": "IV", "T": "T", "TC": "TC", "EC": "EC", "IVC": "IVC", "TCm": "TCm",
                "umbra_le": "Umbra", "umbra_le_official": "UmbraLE", "umbra_le_official_noagg": "UmbraLEnoagg",
                "duckdb": "DuckDB", "Enc": "Enc", "IVnc": "IVnc", "Tnc": "Tnc"}
# What each configuration is, for the comments in eval_ladder_values.tex
LADDER_DESCR = {"F": "Flat", "E": "Eager", "IV": "Index Views", "T": "Telescoping", "TC": "Telescoping + Collapsing",
                "EC": "Eager + Collapsing", "IVC": "Index Views + Collapsing",
                "TCm": "Telescoping + Collapsing without count caching (TCnc)",
                "umbra_le": "Umbra (default configuration)",
                "umbra_le_official": "Umbra L&E (lookup & expand)",
                "umbra_le_official_noagg": "Umbra L&E without eager aggregation", "duckdb": "DuckDB",
                "Enc": "Eager without count caching", "IVnc": "Index Views without count caching",
                "Tnc": "Telescoping without count caching"}
D = LADDER_DESCR    # the descriptions in eval_text_values.tex use the same names


def ladder_values(run):
    """The ablation figure: count(*) total time [s] and largest memory [GiB] per configuration, and the factor of each
    step over the previous one (2 decimals below 1.1, else 1). EC / IVC memory: the bottom-insert queries, which hold
    every maximum."""
    t, m = run.time, run.mem
    tt = {c: sum(t[("count", c)].values()) for c in ("F", "E", "IV", "T", "TC", "EC", "IVC", "TCm", "umbra_le",
          "umbra_le_official", "umbra_le_official_noagg", "duckdb", "Enc", "IVnc", "Tnc") if run.has("count", c)}
    mm = {c: max(m[("count", c)].values()) / GiB for c in ("F", "E", "IV", "T", "TC", "EC", "IVC") if ("count", c) in m}
    name, descr = LADDER_NAMES, LADDER_DESCR
    fac = lambda a, b: f"{a / b:.2f}" if a / b < 1.1 else f"{a / b:.1f}"
    # EC / IVC are measured on the bottom-insert queries only (Run._derive)
    filled = lambda c: " (E's / IV's time on the other queries)" if c in ("EC", "IVC") else ""
    bi = lambda c: ", bottom-insert queries only" if c in ("EC", "IVC") else ""
    lines = [f"% evTime*: count(*) total time [s] = sum of the per-query medians over the CE corpus; evMem*: largest "
             f"count(*) memory of one query [GiB] (peak RSS - RSS at start); evFac*<A><B>: A / B, the step from A to B "
             f"(> 1: B is faster / needs less memory)"]
    lines += [f"\\def\\evTime{name[c]}{{{x:.1f}}}% {descr[c]}: count(*) total time [s]{filled(c)}" for c, x in tt.items()]
    lines += [f"\\def\\evMem{name[c]}{{{x:.2f}}}% {descr[c]}: largest count(*) memory [GiB]{bi(c)}" for c, x in mm.items()]
    # with count caching: E -> IV -> T -> TC, E -> EC, and caching on TC; without: Enc -> IVnc -> Tnc -> TCm and what
    # caching adds per step; the Collapsing line EC -> IVC -> TC
    pairs = [("E", "IV"), ("IV", "T"), ("T", "TC"), ("E", "EC"), ("TCm", "TC")]
    pairs += [p for p in (("Enc", "IVnc"), ("IVnc", "Tnc"), ("Tnc", "TCm"), ("Enc", "E"), ("IVnc", "IV"), ("Tnc", "T")) if p[0] in tt]
    pairs += [p for p in (("EC", "IVC"), ("IVC", "TC")) if p[0] in tt and p[1] in tt]
    lines += [f"\\def\\evFacTime{name[a]}{name[b]}{{{fac(tt[a], tt[b])}}}% count(*) total time {descr[a]} / {descr[b]}"
              for a, b in pairs]
    mem_pairs = [("E", "IV"), ("IV", "T"), ("T", "TC"), ("E", "EC")] + [p for p in (("EC", "IVC"), ("IVC", "TC")) if p[0] in mm and p[1] in mm]
    lines += [f"\\def\\evFacMem{name[a]}{name[b]}{{{fac(mm[a], mm[b])}}}% largest count(*) memory {descr[a]} / {descr[b]}"
              for a, b in mem_pairs]
    return lines
