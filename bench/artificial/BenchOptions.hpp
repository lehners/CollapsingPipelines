#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/SettingParser.hpp"
#include "factDB/queryc/ExecutionMode.hpp"
#include <string_view>
// ---------------------------------------------------------------------------------------------------
namespace factDB::artificial {
// ---------------------------------------------------------------------------------------------------
// NOTE on the short characters below: EnumParser::parse() tests `nv[0] == c` *before* it compares the
// full name, so a short character that equals the first character of a *different* entry's name hides
// that name completely. The benchmark type names are lower case and share prefixes (diagonal*, scale*),
// so digits are used as short characters.
// The execution mode names are upper case, so lower case characters are safe there.
// ---------------------------------------------------------------------------------------------------
/// The data generation / benchmark scenario, selected with -t.
enum class BenchmarkType {
   growing1NoDups,
   diagonalUniform,
   diagonalZipf,
   scaleUniform,
   scaleZipf,
   alphaZipf,
   tradeoff,
   // The pipeline microbenchmarks below use their own generator and query shape
   // (bench/pipelines_artificial/), not DataGen/QueryTrees.
   pipesFanout,
   pipesJoins,
   // The chain microbenchmark (bench/chains/): one configuration given by --spec, or a sweep.
   chains,
   chainsBreakers,
   chainsBottomInsert,
   chainsNested,
   chainsRequired,
   chainsRightDeep,
   chainsCollapsing,
   chainsUniform
};
// ---------------------------------------------------------------------------------------------------
// The names are part of the command line interface (README, bench/scripts/*.sh, bench/py/experiment/*).
static constexpr auto benchmarkTypeParser = settinghelper::makeEnumParser(
   std::tuple{BenchmarkType::growing1NoDups, "growing1NoDups", '0'},
   std::tuple{BenchmarkType::diagonalUniform, "diagonalUniform", '1'},
   std::tuple{BenchmarkType::diagonalZipf, "diagonalZipf", '2'},
   std::tuple{BenchmarkType::scaleUniform, "scaleUniform", '3'},
   std::tuple{BenchmarkType::scaleZipf, "scaleZipf", '4'},
   std::tuple{BenchmarkType::alphaZipf, "alphaZipf", '5'},
   std::tuple{BenchmarkType::tradeoff, "tradeoff", '6'},
   std::tuple{BenchmarkType::pipesFanout, "pipesFanout", '7'},
   std::tuple{BenchmarkType::pipesJoins, "pipesJoins", '8'},
   std::tuple{BenchmarkType::chains, "chains", 'A'},
   std::tuple{BenchmarkType::chainsBreakers, "chainsBreakers", 'B'},
   std::tuple{BenchmarkType::chainsBottomInsert, "chainsBottomInsert", 'C'},
   std::tuple{BenchmarkType::chainsNested, "chainsNested", 'D'},
   std::tuple{BenchmarkType::chainsRequired, "chainsRequired", 'E'},
   std::tuple{BenchmarkType::chainsRightDeep, "chainsRightDeep", 'F'},
   std::tuple{BenchmarkType::chainsCollapsing, "chainsCollapsing", 'G'},
   std::tuple{BenchmarkType::chainsUniform, "chainsUniform", 'H'});
// ---------------------------------------------------------------------------------------------------
/// The benchmarks that -a (runAll) executes. growing1NoDups is deliberately not part of it.
static constexpr std::array runAllTypes{
   BenchmarkType::diagonalUniform,
   BenchmarkType::diagonalZipf,
   BenchmarkType::scaleUniform,
   BenchmarkType::scaleZipf,
   BenchmarkType::alphaZipf,
   BenchmarkType::tradeoff};
// ---------------------------------------------------------------------------------------------------
/// The execution mode as it is selected with -m. Several of these map onto the same
/// queryc::ExecutionMode and only differ in the settings they imply.
enum class BenchExecutionMode {
   Graphviz,
   CodegenFactorized,
   CodegenFactorizedPregen,
   CodegenFactorizedNoCache,
   CodegenFlat,
   CodegenFlatPregen,
   FTreeComposition,
   SQL
};
// ---------------------------------------------------------------------------------------------------
static constexpr auto benchExecutionModeParser = settinghelper::makeEnumParser(
   std::tuple{BenchExecutionMode::Graphviz, "Graphviz", 'g'},
   std::tuple{BenchExecutionMode::CodegenFactorized, "CodegenFactorized", 'f'},
   std::tuple{BenchExecutionMode::CodegenFactorizedPregen, "CodegenFactorizedPregen", 'p'},
   std::tuple{BenchExecutionMode::CodegenFactorizedNoCache, "CodegenFactorizedNoCache", 'n'},
   std::tuple{BenchExecutionMode::CodegenFlat, "CodegenFlat", 'l'},
   std::tuple{BenchExecutionMode::CodegenFlatPregen, "CodegenFlatPregen", 'L'},
   std::tuple{BenchExecutionMode::FTreeComposition, "FTreeComposition", 'c'},
   std::tuple{BenchExecutionMode::SQL, "SQL", 's'});
// ---------------------------------------------------------------------------------------------------
/// Everything the benchmark driver derives from the execution mode.
struct ExecutionModeConfig {
   /// The execution mode that is passed on to codegen.executionMode
   queryc::ExecutionMode execution;
   /// Value for codegen.cacheCountStar
   bool cacheCountStar;
   /// Run the pregenerated queries instead of compiling them here
   bool pregen;
   /// Banner that is printed for this mode
   std::string_view header;
};
// ---------------------------------------------------------------------------------------------------
constexpr ExecutionModeConfig getExecutionModeConfig(BenchExecutionMode mode) {
   switch (mode) {
      case BenchExecutionMode::Graphviz:
         return {queryc::ExecutionMode::Graphviz, true, false, "Plan"};
      case BenchExecutionMode::CodegenFactorized:
         return {queryc::ExecutionMode::CodegenFactorized, true, false, "Factorized + Tbb Parallel Vector"};
      case BenchExecutionMode::CodegenFactorizedPregen:
         return {queryc::ExecutionMode::CodegenFactorized, true, true, "Factorized + Tbb Parallel Vector"};
      case BenchExecutionMode::CodegenFactorizedNoCache:
         return {queryc::ExecutionMode::CodegenFactorized, false, false, "Factorized + Tbb Parallel Vector"};
      case BenchExecutionMode::CodegenFlat:
         return {queryc::ExecutionMode::CodegenFlat, true, false, "CodegenFlat"};
      case BenchExecutionMode::CodegenFlatPregen:
         return {queryc::ExecutionMode::CodegenFlat, true, true, "CodegenFlat"};
      case BenchExecutionMode::FTreeComposition:
         return {queryc::ExecutionMode::FTreeComposition, true, false, "FTreeComposition"};
      case BenchExecutionMode::SQL:
         return {queryc::ExecutionMode::SQL, true, false, "SQL"};
   }
   return {queryc::ExecutionMode::Graphviz, true, false, "Plan"}; // unreachable, the parser rejects everything else
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::artificial
// ---------------------------------------------------------------------------------------------------
