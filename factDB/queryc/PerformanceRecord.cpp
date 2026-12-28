// ---------------------------------------------------------------------------------------------------
#include "factDB/queryc/PerformanceRecord.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/Setting.hpp"
#include "fmt/format.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <malloc.h>
#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/parallel_for.h>
#include <oneapi/tbb/scalable_allocator.h>
#include <oneapi/tbb/task_arena.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB::queryc {
// ---------------------------------------------------------------------------------------------------
using namespace std;
// ---------------------------------------------------------------------------------------------------
static constexpr auto timeUnitParser = settinghelper::makeEnumParser(
   std::tuple{TimeUnits::s, "s", 's'},
   std::tuple{TimeUnits::ms, "ms", 'm'},
   std::tuple{TimeUnits::µs, "µs", 'i'},
   std::tuple{TimeUnits::ns, "ns", 'n'});
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<TimeUnits::UnitsEmum> statisticsTimeUnit("statistics.TimeUnit", TimeUnits::s, &timeUnitParser);
static factDB::Setting<bool> statisticsShort("statistics.short", false);
static factDB::Setting<bool> statisticsIndividuals("statistics.individuals", false);
static factDB::Setting<bool> statisticsSilent("statistics.silent", false);
// Off by default: a /proc read and write at every pipeline border is visible on millisecond queries.
static factDB::Setting<bool> statisticsPeakMemory("statistics.peakMemory", false);
// ---------------------------------------------------------------------------------------------------
std::string_view TimeUnits::toString(factDB::queryc::TimeUnits::UnitsEmum unit) {
   switch (unit) {
      case s: return "s";
      case ms: return "ms";
      case µs: return "µs";
      case ns: return "ns";
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
std::string_view TimeUnits::getUnitString() {
   return TimeUnits::toString(statisticsTimeUnit.get());
}
// ---------------------------------------------------------------------------------------------------
TimeUnits::UnitsEmum TimeUnits::fromString(std::string_view unit_str) {
   if (unit_str == "s"sv) {
      return s;
   } else if (unit_str == "ms"sv) {
      return ms;
   } else if (unit_str == "µs"sv) {
      return µs;
   } else if (unit_str == "ns"sv) {
      return ns;
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
double TimeUnits::scaleTime(double time) {
   switch (statisticsTimeUnit.get()) {
      case s: return time * 1;
      case ms: return time * 1000;
      case µs: return time * 1000000;
      case ns: return time * 1000000000;
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
std::string PerformanceRecord::stats::genTimingString() const {
   return fmt::format("{:.7f} min, {:7f} max, {:7f} median, {:2f}% relMAD, {:7f} avg, {:7f} sdev",
                      TimeUnits::scaleTime(min), TimeUnits::scaleTime(max), TimeUnits::scaleTime(median),
                      TimeUnits::scaleTime(relMadTime()) * 100, TimeUnits::scaleTime(mean), TimeUnits::scaleTime(standardDeviation));
}
// ---------------------------------------------------------------------------------------------------
// Bytes, unscaled: genTimingString scales by the time unit.
static std::string genByteString(const auto& s) {
   return fmt::format("{:.0f} min, {:.0f} max, {:.0f} median, {:2f}% relMAD, {:.0f} avg, {:.0f} sdev", s.min, s.max, s.median,
                      s.relMadTime() * 100, s.mean, s.standardDeviation);
}
// ---------------------------------------------------------------------------------------------------
void PerformanceRecord::stats::calcStats() {
   if (times.empty()) return;
   auto times_copy = times;
   sort(times_copy.begin(), times_copy.end());
   min = times_copy.front();
   max = times_copy.back();
   median = times_copy[times.size() / 2];

   double sum = 0, squaredSum = 0;
   vector<double> deviations;
   deviations.reserve(times.size());

   for (const auto t : times) {
      sum += t;
      squaredSum += t * t;
      deviations.push_back(abs(t - median));
   }

   // Take the median of the deviations to get a robust measure for the variability
   nth_element(deviations.begin(), deviations.begin() + (deviations.size() / 2), deviations.end()); // NOLINT
   medianAbosulteDeviation = deviations[deviations.size() / 2];

   mean = sum / times.size(); // NOLINT
   standardDeviation = sqrt(squaredSum / times.size() - mean * mean); // NOLINT
}
// ---------------------------------------------------------------------------------------------------
void PerformanceRecord::computeStatistics() {
   statsCompilation.calcStats();
   statsExecution.calcStats();
   statsStorage.calcStats();

   for (auto& intermediate : intermediateTimes)
      intermediate.calcStats();
   for (auto& intermediate : intermediateStorage)
      intermediate.calcStats();
   statsPeak.calcStats();
   statsRssAtStart.calcStats();
   for (auto& intermediate : intermediatePeak)
      intermediate.calcStats();
}
// ---------------------------------------------------------------------------------------------------
void PerformanceRecord::printTimes(std::ostream& stream) {
   for (size_t idx = 0; auto& time : statsExecution.times) {
      stream << idx++ << ": " << time << std::endl;
   }
}
// ---------------------------------------------------------------------------------------------------
void PerformanceRecord::printStatistics(std::ostream& stream) {
   if (statisticsSilent.get() || statsExecution.times.empty())
      return;
   computeStatistics();

   auto timeUnit = TimeUnits::toString(statisticsTimeUnit.get());
   std::string runCountInfoExecution, runCountInfoCompile;
   if (!statisticsShort.get()) {
      auto warmups = SettingBase::getSetting<size_t>("run.warmup"sv, false);
      auto repetitions = factDB::SettingBase::getSetting<size_t>("run.repeat"sv, false);

      runCountInfoExecution = fmt::format("{} warmups, {} runs, ", !warmups ? 0 : warmups->get(), getExecutionTimes().size());
      runCountInfoCompile = fmt::format("{} warmups, {} runs, ", !repetitions ? 0 : repetitions->get(), getCompilationTimes().size());
   }

   stream << fmt::format(" [{}] execution: ({}{})", timeUnit, runCountInfoExecution, statsExecution.genTimingString())
          << fmt::format(" [{}] compilation: ({}{})", timeUnit, runCountInfoCompile, statsCompilation.genTimingString()) << std::endl;
   for (size_t idx = 0; auto& intermediate : intermediateTimes)
      stream << "    --" << ++idx << "(" << intermediate.genTimingString() << ")" << std::endl;
#ifdef TRACE_ALLOCATIONS
   for (size_t idx = 0; auto& intermediate : intermediateStorage)
      stream << "    --storage " << ++idx << "(" << intermediate.genTimingString() << ")" << std::endl;
   stream << fmt::format(" [byte] required storage: ({})", statsStorage.genTimingString()) << std::endl
          << std::endl;
#endif
   if (!statsPeak.times.empty()) {
      for (size_t idx = 0; auto& intermediate : intermediatePeak)
         stream << "    --peak " << ++idx << "(" << genByteString(intermediate) << ")" << std::endl;
      stream << fmt::format(" [byte] peak memory: ({})", genByteString(statsPeak)) << std::endl
             << fmt::format(" [byte] rss at start: ({})", genByteString(statsRssAtStart)) << std::endl;
   }

   if (statisticsIndividuals.get())
      for (auto a : getExecutionTimes())
         std::cout << "ex: " << TimeUnits::scaleTime(a) << std::endl;
}
// ---------------------------------------------------------------------------------------------------
void PerformanceRecorderExecution::finalize() const {
   if (record != nullptr && !invalidated) {
      record->addExecutionTime(std::chrono::duration<double>(times[idx - 1].first - times[0].first).count());
      record->addRequiredStorage(std::chrono::duration<double>(times[idx - 1].second - times[0].second).count());
      if (record->intermediateTimes.empty()) {
         record->intermediateTimes.resize(idx - 1);
         record->intermediateStorage.resize(idx - 1);
      }
      for (size_t i = 0; i < idx - 1; ++i) {
         record->intermediateTimes[i].times.push_back(std::chrono::duration<double>(times[i + 1].first - times[i].first).count());
         record->intermediateStorage[i].times.push_back(times[i + 1].second - times[i].second);
      }
      if (trackPeak) {
         if (record->intermediatePeak.empty())
            record->intermediatePeak.resize(idx - 1);
         size_t peak = 0;
         // peaks[i + 1] is read at the end of part i.
         for (size_t i = 0; i < idx - 1; ++i) {
            record->intermediatePeak[i].times.push_back(peaks[i + 1]);
            peak = std::max(peak, peaks[i + 1]);
         }
         record->statsPeak.times.push_back(peak);
         record->statsRssAtStart.times.push_back(rssAtStart);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
bool PerformanceRecorderExecution::peakMemoryEnabled() {
   return statisticsPeakMemory.get();
}
// ---------------------------------------------------------------------------------------------------
// The `<field>:  <n> kB` line of /proc/self/status, in bytes; 0 if missing.
static size_t readStatusKb(const char* field) {
   FILE* f = fopen("/proc/self/status", "r");
   if (f == nullptr)
      return 0;
   char line[256];
   size_t kb = 0;
   const size_t len = strlen(field);
   while (fgets(line, sizeof(line), f) != nullptr)
      if (strncmp(line, field, len) == 0) {
         kb = strtoull(line + len, nullptr, 10);
         break;
      }
   fclose(f);
   return kb * 1024;
}
// ---------------------------------------------------------------------------------------------------
static void resetPeakRss() {
   if (FILE* f = fopen("/proc/self/clear_refs", "w"); f != nullptr) {
      fputs("5", f);
      fclose(f);
   }
}
// ---------------------------------------------------------------------------------------------------
size_t PerformanceRecorderExecution::takePeakRss() {
   const size_t peak = readStatusKb("VmHWM:");
   resetPeakRss();
   return peak;
}
// ---------------------------------------------------------------------------------------------------
// tbbmalloc keeps freed blocks in each thread's own caches, which only that thread can empty; CLEAN_ALL_BUFFERS then
// returns them to the OS. Without the per-thread step, much of an earlier query's freed memory stays resident.
static void cleanEveryThreadsBuffers() {
   std::mutex mutex;
   std::unordered_set<std::thread::id> cleaned;
   const size_t threads = tbb::this_task_arena::max_concurrency();
   for (int round = 0; round < 50 && cleaned.size() < threads; ++round)
      tbb::parallel_for(tbb::blocked_range<size_t>(0, threads * 8, 1), [&](const tbb::blocked_range<size_t>&) {
         scalable_allocation_command(TBBMALLOC_CLEAN_THREAD_BUFFERS, nullptr);
         {
            std::lock_guard guard(mutex);
            cleaned.insert(std::this_thread::get_id());
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1)); // lets the other workers take the remaining tasks
      });
}
// ---------------------------------------------------------------------------------------------------
size_t PerformanceRecorderExecution::releaseAndMeasureRss() {
   cleanEveryThreadsBuffers();
   scalable_allocation_command(TBBMALLOC_CLEAN_ALL_BUFFERS, nullptr);
   malloc_trim(0);
   resetPeakRss();
   return readStatusKb("VmRSS:");
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::queryc
