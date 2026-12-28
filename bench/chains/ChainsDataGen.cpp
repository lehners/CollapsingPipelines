// ---------------------------------------------------------------------------------------------------
#include "bench/chains/ChainsDataGen.hpp"
#include "factDB/config.h"
#include "factDB/gen/tables/table_chains.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <fcntl.h>
#include <fmt/format.h>
#include <sys/file.h>
#include <unistd.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB::chains {
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
namespace fs = std::filesystem;
// ---------------------------------------------------------------------------------------------------
constexpr std::string_view dataPath = "/bench/data/chains";
// ---------------------------------------------------------------------------------------------------
/// `fanout` tuples (key, unique id) per key in [0, keys).
std::vector<std::pair<uint32_t, uint32_t>> genFanout(size_t keys, size_t fanout) {
   // The columns are int, so every value must fit into an int32.
   if (keys * fanout > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
      throw std::runtime_error(fmt::format("chains: {} keys x fan-out {} exceed the int domain", keys, fanout));
   std::vector<std::pair<uint32_t, uint32_t>> result;
   result.reserve(keys * fanout);
   for (size_t key = 0; key != keys; ++key)
      for (size_t i = 0; i != fanout; ++i)
         result.emplace_back(key, result.size());
   return result;
}
// ---------------------------------------------------------------------------------------------------
/// FNV-1a over a file's bytes, or nullopt if it cannot be read: a fingerprint, not a cryptographic hash.
std::optional<uint64_t> hashFile(const std::string& path) {
   std::ifstream in(path, std::ios::binary);
   if (!in) return std::nullopt;
   uint64_t hash = 14695981039346656037ull;
   std::array<char, 1 << 16> buffer;
   while (in.read(buffer.data(), buffer.size()) || in.gcount()) {
      for (std::streamsize i = 0; i != in.gcount(); ++i)
         hash = (hash ^ static_cast<unsigned char>(buffer[i])) * 1099511628211ull;
   }
   return hash;
}
// ---------------------------------------------------------------------------------------------------
uint64_t hashString(std::string_view text) {
   uint64_t hash = 14695981039346656037ull;
   for (char c : text)
      hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
   return hash;
}
// ---------------------------------------------------------------------------------------------------
/// The .tbl load cache next to a CSV, written by the table's own loader so the layout cannot diverge.
void genTbl(size_t table, const std::string& csv) {
   switch (table) {
      case 0: tables::chains0{}.genTblFiles(csv, ','); break;
      case 1: tables::chains1{}.genTblFiles(csv, ','); break;
      case 2: tables::chains2{}.genTblFiles(csv, ','); break;
      case 3: tables::chains3{}.genTblFiles(csv, ','); break;
      case 4: tables::chains4{}.genTblFiles(csv, ','); break;
      case 5: tables::chains5{}.genTblFiles(csv, ','); break;
      case 6: tables::chains6{}.genTblFiles(csv, ','); break;
      case 7: tables::chains7{}.genTblFiles(csv, ','); break;
      default: throw std::logic_error(fmt::format("chains: no table chains{}", table));
   }
}
// ---------------------------------------------------------------------------------------------------
/// An exclusive flock on `path`, held until destruction: one process writes a configuration, the others wait.
struct FileLock {
   int fd;
   explicit FileLock(const std::string& path) : fd(::open(path.c_str(), O_CREAT | O_RDWR, 0664)) {
      if (fd < 0 || ::flock(fd, LOCK_EX) != 0) throw std::runtime_error(fmt::format("chains: cannot lock {}", path));
   }
   ~FileLock() { ::close(fd); }
   FileLock(const FileLock&) = delete;
   FileLock& operator=(const FileLock&) = delete;
};
// ---------------------------------------------------------------------------------------------------
std::string readFile(const std::string& path) {
   std::ifstream in(path);
   std::stringstream content;
   content << in.rdbuf();
   return content.str();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
ChainsDataGen::ChainsDataGen(const ChainsSpec& spec_) : spec(spec_), outPath(fmt::format("{}/{}", dataPath, spec_.queryName())) {}
// ---------------------------------------------------------------------------------------------------
std::vector<ChainsDataGen::Table> ChainsDataGen::generate() const {
   std::vector<Table> tables;
   const size_t keys = spec.rows / spec.share;

   auto& s = tables.emplace_back();
   s.reserve(spec.rows);
   for (size_t id = 0; id != spec.rows; ++id)
      s.emplace_back(id, id % keys);

   tables.push_back(genFanout(keys, spec.fanout));
   const size_t chainValues = tables.back().size();

   for (const auto& join : spec.joins) {
      // The values J_i joins on: S.a, B.b (one per B tuple) or the shared key S.b.
      size_t values = spec.rows;
      if (join.onChain) values = chainValues;
      if (join.onSharedKey) values = keys;
      tables.push_back(genFanout(values, join.fanout));
   }

   std::mt19937 generator(123);
   for (auto& table : tables)
      std::shuffle(table.begin(), table.end(), generator);
   return tables;
}
// ---------------------------------------------------------------------------------------------------
std::string ChainsDataGen::genManifest(const std::string& dir) const {
   std::string manifest = fmt::format("generator {}\nspec {} rows {}\n", generatorVersion, spec.toString(), spec.rows);
   auto addFile = [&](const std::string& name) {
      auto path = fmt::format("{}/{}", dir, name);
      auto hash = hashFile(path);
      manifest += hash ? fmt::format("file {} {} {:016x}\n", name, fs::file_size(path), *hash) : fmt::format("file {} missing\n", name);
   };
   for (size_t t = 0; t != 2 + spec.joins.size(); ++t) {
      addFile(tableName(t) + ".csv");
      addFile(tableName(t) + ".csv.tbl");
   }
   addFile("load.sql");
   return manifest;
}
// ---------------------------------------------------------------------------------------------------
std::string ChainsDataGen::getLoadPath() const {
   return fmt::format("{}{}/load.sql", CURRENT_SRC_DIR, outPath);
}
// ---------------------------------------------------------------------------------------------------
void ChainsDataGen::write() const {
   const std::string root = std::string(CURRENT_SRC_DIR) + std::string(dataPath);
   const std::string dir = std::string(CURRENT_SRC_DIR) + outPath;
   const std::string name = spec.queryName();
   fs::create_directories(root);
   FileLock lock(fmt::format("{}/{}.lock", root, name));

   const std::string manifestPath = dir + "/manifest.txt";
   bool reused = fs::exists(manifestPath) && readFile(manifestPath) == genManifest(dir);
   if (!reused) {
      // Only the lock holder writes, so any temporary directory of this configuration is a killed run's leftover.
      const std::string tmpPrefix = fmt::format(".{}.tmp.", name);
      for (const auto& entry : fs::directory_iterator(root))
         if (entry.path().filename().string().starts_with(tmpPrefix)) fs::remove_all(entry.path());
      const std::string tmp = fmt::format("{}/{}{}", root, tmpPrefix, ::getpid());
      fs::create_directories(tmp);

      auto tables = generate();
      // The paths in load.sql are resolved against the current working directory (like bench/ce/load.sql),
      // so the benchmark has to be started from the repository root.
      std::ofstream loadSQL(tmp + "/load.sql");
      for (size_t t = 0; t != tables.size(); ++t) {
         auto csv = fmt::format("{}/{}.csv", tmp, tableName(t));
         {
            std::ofstream out(csv);
            for (const auto& [a, b] : tables[t])
               out << a << ',' << b << '\n';
         }
         genTbl(t, csv);
         loadSQL << fmt::format("copy {} from '.{}/{}.csv' DELIMITER ',';", tableName(t), outPath, tableName(t)) << std::endl;
      }
      loadSQL.close();
      std::ofstream(tmp + "/manifest.txt") << genManifest(tmp);

      fs::remove_all(dir);
      fs::rename(tmp, dir);
   }
   // DatabaseLoadUtil::genChains, i.e. a standalone generated chains query, loads the configuration last
   // prepared in this checkout.
   fs::copy_file(dir + "/load.sql", CURRENT_SRC_DIR "/bench/chains/load.sql", fs::copy_options::overwrite_existing);

   std::cerr << fmt::format("chains: data {} {} fingerprint={:016x}", name, reused ? "reused" : "generated", hashString(readFile(manifestPath))) << std::endl;
}
// ---------------------------------------------------------------------------------------------------
std::optional<uint64_t> ChainsDataGen::expectedCount() const {
   uint64_t total = spec.rows;
   if (__builtin_mul_overflow(total, spec.fanout, &total)) return std::nullopt;
   for (const auto& join : spec.joins)
      if (__builtin_mul_overflow(total, join.fanout, &total)) return std::nullopt;
   return total;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::chains
// ---------------------------------------------------------------------------------------------------
