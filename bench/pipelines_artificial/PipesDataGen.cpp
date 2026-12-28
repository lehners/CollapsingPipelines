// ---------------------------------------------------------------------------------------------------
#include "bench/pipelines_artificial/PipesDataGen.hpp"
#include "factDB/config.h"
#include "factDB/infra/Setting.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <unordered_set>
#include <fmt/format.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
namespace {
constexpr std::string_view dataPath = "/bench/data/pipes";
} // namespace
// ---------------------------------------------------------------------------------------------------
PipesDataGen::PipesDataGen(size_t rowCount, size_t domain_) : domain(domain_), outPath(dataPath) {
   if (domain == 0) throw std::runtime_error("pipes: --domain must be positive");
   // Rejection sampling below cannot terminate if more distinct pairs are asked for than exist.
   // The comparison is done in a way that cannot overflow for the domains we care about.
   if (domain < (1ull << 32) && rowCount > static_cast<size_t>(domain) * domain)
      throw std::runtime_error(fmt::format("pipes: cannot draw {} distinct pairs from a domain of {}", rowCount, domain));

   std::mt19937 generator(123);
   std::uniform_int_distribution<uint32_t> dist(0, static_cast<uint32_t>(domain - 1));

   std::unordered_set<uint64_t> seen;
   seen.reserve(rowCount * 2);
   rows.reserve(rowCount);
   while (rows.size() != rowCount) {
      uint32_t s = dist(generator);
      uint32_t d = dist(generator);
      if (seen.insert((static_cast<uint64_t>(s) << 32) | d).second)
         rows.emplace_back(s, d);
   }
}
// ---------------------------------------------------------------------------------------------------
std::string PipesDataGen::getLoadPath() const {
   return CURRENT_SRC_DIR "/bench/pipelines_artificial/load.sql";
}
// ---------------------------------------------------------------------------------------------------
void PipesDataGen::write() const {
   // Not gated on `bench.artificial.generateData` (-g), unlike DataGen::write(): every configuration needs different data
   // in the same table, so skipping the rewrite would validate the query against the wrong table.
   auto dir = std::string(CURRENT_SRC_DIR) + outPath;
   if (!std::filesystem::exists(dir)) std::filesystem::create_directories(dir);

   auto csv = fmt::format("{}/{}.csv", dir, tableName);
   std::cout << "data output path: " << csv << std::endl;
   {
      std::ofstream out(csv);
      for (const auto& [s, d] : rows)
         out << s << ',' << d << '\n';
   }
   {
      // The path in load.sql is resolved against the current working directory (like bench/ce/load.sql),
      // so the benchmark has to be started from the repository root.
      std::ofstream loadSQL(getLoadPath());
      loadSQL << fmt::format("copy {} from '.{}/{}.csv' DELIMITER ',';", tableName, outPath, tableName) << std::endl;
   }
}
// ---------------------------------------------------------------------------------------------------
std::optional<uint64_t> PipesDataGen::expectedCount(size_t joins) const {
   std::vector<uint64_t> fs(domain, 0);
   std::vector<uint64_t> fd(domain, 0);
   for (const auto& [s, d] : rows) {
      ++fs[s];
      ++fd[d];
   }

   uint64_t total = 0;
   for (const auto& [s, d] : rows) {
      uint64_t term = 1;
      for (size_t i = 0; i != joins; ++i)
         if (__builtin_mul_overflow(term, fd[d], &term)) return std::nullopt;
      if (__builtin_add_overflow(total, term, &total)) return std::nullopt;
   }
   return total;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
