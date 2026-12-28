#pragma once
// ---------------------------------------------------------------------------------------------------
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
/// Uniformly distributed (s, d) pairs for the pipeline microbenchmark.
///
/// Every relation of the query (c, b_0..b_{N-1}, d) is an alias of the single `pipesUniform` table, so
/// one instance covers a whole configuration. The interface mirrors the parts of DataGen that
/// bench/artificial/bench.cpp's executeQuery() uses, so both can drive it.
struct PipesDataGen {
   /// The table every relation in the query aliases.
   static constexpr std::string_view tableName = "pipesUniform";

   /// Draws `rows` *distinct* pairs uniformly from [0, domain) x [0, domain). Distinctness keeps the
   /// declared primary key(s, d) truthful; it does not constrain fs[s], which stays at ~rows/domain.
   PipesDataGen(size_t rows, size_t domain);

   /// Writes the CSV and the load.sql pointing at it. Unlike DataGen::write() not gated on
   /// `bench.artificial.generateData` (-g): every configuration needs different data in the same table.
   void write() const;
   /// No-op: the pairs are produced in random order already. Present so executeQuery() can drive this.
   void shuffle() const {}

   std::string getLoadPath() const;
   const std::string& getOutPath() const { return outPath; }

   /// Exact size of the N-sibling fan-out result: sum over the rows of fs[s]^N * fd[d].
   ///
   /// Returns nullopt when that does not fit into a uint64_t. Such a configuration must not be run at
   /// all: the count(*) in the generated code accumulates in 64 bits, so it would return a wrong number
   /// whether or not anyone validates it. Accumulated with checked arithmetic, so this is exact rather
   /// than a conservative bound.
   std::optional<uint64_t> expectedCount(size_t joins) const;

   size_t getRowCount() const { return rows.size(); }
   size_t getDomain() const { return domain; }

   private:
   size_t domain;
   std::vector<std::pair<uint32_t, uint32_t>> rows;
   std::string outPath;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
