#pragma once
// ---------------------------------------------------------------------------------------------------
// Counters for one instrumented, untimed run, compiled in only with the CMake option FACTDB_QUERY_COUNTERS (which
// defines FACTDB_QUERY_COUNTERS for every translation unit of that build). Without it every hook below is an empty
// macro, so a normal build is unaffected.
//
// What is counted, per query run (PerformanceRecorderExecution::start() resets, stop() prints):
// - per part (`--N` of the timing output; the part a counter lands in is the one the recorder is in):
//   `lookup` calls, `lookupNext` calls, physical chain hops of both (entries passed over, incl. entries of other keys),
//   and `lookupNext` calls per chain entry. A loop over a chain (`for (e = first; e; e = lookupNext(e))`) calls
//   lookupNext once per entry it visits, so the calls are the visited entries; an entry visited again by a later
//   walk counts again. "Enumerations per chain entry" = visits / distinct entries.
// - per bottom insert (operator id): probe tuples, probe tuples with a match, and appends (iterations of the chain
//   loop, one append each). Append factor = appends / matched; meaningful without Collapsing, where every element of
//   a key gets its own append.
// Output: `COUNTERS part=<N> lookups= lookupHops= lookupNext= nextHops= visitedEntries= distinctEntries= maxVisits=`
// per part with any activity, one `COUNTERS total ...` line over all parts (distinct entries over the whole run), and
// `BICOUNTERS op=<id> probes= matched= appends=` per bottom insert.
// ---------------------------------------------------------------------------------------------------
#ifdef FACTDB_QUERY_COUNTERS
#include "tbb/enumerable_thread_specific.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iostream>
#include <map>
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
namespace factDB::counters {
// ---------------------------------------------------------------------------------------------------
struct PartCounters {
   size_t lookups = 0, lookupHops = 0, lookupNext = 0, nextHops = 0;
   std::unordered_map<const void*, size_t> visits; // chain entry -> lookupNext calls on it
};
struct BICounters {
   size_t probes = 0, matched = 0, appends = 0;
};
struct Local {
   std::map<size_t, PartCounters> parts;
   std::map<size_t, BICounters> bottomInserts;
};
// ---------------------------------------------------------------------------------------------------
inline tbb::enumerable_thread_specific<Local> state;
inline std::atomic<size_t> currentPart{0};
// ---------------------------------------------------------------------------------------------------
inline PartCounters& part() { return state.local().parts[currentPart.load(std::memory_order_relaxed)]; }
inline void lookup(size_t hops) {
   auto& p = part();
   ++p.lookups;
   p.lookupHops += hops;
}
inline void lookupNext(const void* entry, size_t hops) {
   auto& p = part();
   ++p.lookupNext;
   p.nextHops += hops;
   ++p.visits[entry];
}
inline void biProbe(size_t op, bool found) {
   auto& c = state.local().bottomInserts[op];
   ++c.probes;
   c.matched += found;
}
inline void biAppend(size_t op) { ++state.local().bottomInserts[op].appends; }
// ---------------------------------------------------------------------------------------------------
inline void reset() {
   for (auto& l : state)
      l = Local{};
   currentPart.store(0, std::memory_order_relaxed);
}
inline void enterPart(size_t partIdx) { currentPart.store(partIdx, std::memory_order_relaxed); }
// ---------------------------------------------------------------------------------------------------
inline void print(std::ostream& out) {
   std::map<size_t, PartCounters> parts;
   std::map<size_t, BICounters> bottomInserts;
   std::unordered_map<const void*, size_t> allVisits;
   for (auto& l : state) {
      for (auto& [idx, c] : l.parts) {
         auto& p = parts[idx];
         p.lookups += c.lookups;
         p.lookupHops += c.lookupHops;
         p.lookupNext += c.lookupNext;
         p.nextHops += c.nextHops;
         for (auto& [e, n] : c.visits) {
            p.visits[e] += n;
            allVisits[e] += n;
         }
      }
      for (auto& [op, c] : l.bottomInserts) {
         auto& b = bottomInserts[op];
         b.probes += c.probes;
         b.matched += c.matched;
         b.appends += c.appends;
      }
   }
   auto line = [&out](const char* name, const PartCounters& p, const std::unordered_map<const void*, size_t>& visits) {
      size_t visited = 0, maxVisits = 0;
      for (auto& [e, n] : visits) {
         visited += n;
         maxVisits = std::max(maxVisits, n);
      }
      out << "COUNTERS " << name << " lookups=" << p.lookups << " lookupHops=" << p.lookupHops << " lookupNext=" << p.lookupNext
          << " nextHops=" << p.nextHops << " visitedEntries=" << visited << " distinctEntries=" << visits.size() << " maxVisits=" << maxVisits
          << std::endl;
   };
   PartCounters total;
   for (auto& [idx, p] : parts) {
      line(("part=" + std::to_string(idx)).c_str(), p, p.visits);
      total.lookups += p.lookups;
      total.lookupHops += p.lookupHops;
      total.lookupNext += p.lookupNext;
      total.nextHops += p.nextHops;
   }
   line("total", total, allVisits);
   for (auto& [op, b] : bottomInserts)
      out << "BICOUNTERS op=" << op << " probes=" << b.probes << " matched=" << b.matched << " appends=" << b.appends << std::endl;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::counters
// ---------------------------------------------------------------------------------------------------
#define FACTDB_COUNT_LOOKUP(hops) ::factDB::counters::lookup(hops)
#define FACTDB_COUNT_LOOKUP_NEXT(entry, hops) ::factDB::counters::lookupNext(entry, hops)
#define FACTDB_COUNT_BI_PROBE(op, found) ::factDB::counters::biProbe(op, found)
#define FACTDB_COUNT_BI_APPEND(op) ::factDB::counters::biAppend(op)
#define FACTDB_COUNTERS_RESET() ::factDB::counters::reset()
#define FACTDB_COUNTERS_PART(idx) ::factDB::counters::enterPart(idx)
#define FACTDB_COUNTERS_PRINT(out) ::factDB::counters::print(out)
#else
#define FACTDB_COUNT_LOOKUP(hops) ((void) 0)
#define FACTDB_COUNT_LOOKUP_NEXT(entry, hops) ((void) 0)
#define FACTDB_COUNT_BI_PROBE(op, found) ((void) 0)
#define FACTDB_COUNT_BI_APPEND(op) ((void) 0)
#define FACTDB_COUNTERS_RESET() ((void) 0)
#define FACTDB_COUNTERS_PART(idx) ((void) 0)
#define FACTDB_COUNTERS_PRINT(out) ((void) 0)
#endif
// ---------------------------------------------------------------------------------------------------
