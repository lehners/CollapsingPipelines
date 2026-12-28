#pragma once
// ---------------------------------------------------------------------------------------------------
#include "bench/chains/ChainsSpec.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::chains {
// ---------------------------------------------------------------------------------------------------
/// The tables of one ChainsSpec, with exact fan-outs; every table is shuffled with a fixed seed:
/// - S (chains0): a = id in [0, rows), b = id mod (rows / share), the key into B;
/// - B (chains1): `fanout` tuples per key, b unique per tuple;
/// - J_i (chains<2+i>): `fanout` tuples per value of S.a, B.b or the shared key S.b, b unique per tuple.
/// Each configuration is written once into bench/data/chains/<query name>/ (under a lock, via a temporary directory)
/// and reused while its manifest matches the spec, the generator version and the files.
/// The interface mirrors what bench/artificial/bench.cpp's executeQuery() uses.
struct ChainsDataGen {
   /// Bump whenever the generated data changes, so data written by an older generator is not reused.
   static constexpr unsigned generatorVersion = 1;

   explicit ChainsDataGen(const ChainsSpec& spec);

   /// Makes sure this configuration's directory holds valid data, generating it if needed, and prints
   /// `chains: data <query name> <generated|reused> fingerprint=<hash>`.
   void write() const;
   /// No-op: the data is shuffled when generated.
   void shuffle() const {}

   std::string getLoadPath() const;
   const std::string& getOutPath() const { return outPath; }

   /// rows * fanout * prod(J_i fanouts), or nullopt if that does not fit into 64 bits.
   std::optional<uint64_t> expectedCount() const;

   static std::string tableName(size_t table) { return "chains" + std::to_string(table); }

   private:
   using Table = std::vector<std::pair<uint32_t, uint32_t>>;
   std::vector<Table> generate() const;
   /// The manifest's text for the files in `dir`.
   std::string genManifest(const std::string& dir) const;

   ChainsSpec spec;
   /// Relative to the source directory.
   std::string outPath;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::chains
// ---------------------------------------------------------------------------------------------------
