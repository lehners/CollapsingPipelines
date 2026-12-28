// ---------------------------------------------------------------------------------------------------
#include "bench/artificial/BenchOptions.hpp"
#include "bench/artificial/DataGen.hpp"
#include "bench/artificial/QueryTrees.hpp"
#include "bench/chains/ChainsDataGen.hpp"
#include "bench/chains/ChainsQueryTrees.hpp"
#include "bench/pipelines_artificial/PipesDataGen.hpp"
#include "bench/pipelines_artificial/PipesQueryTrees.hpp"
#include "factDB/Database.hpp"
#include "factDB/SQLExecution.hpp"
#include "factDB/config.h"
#include "factDB/infra/IUSet.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/queryc/QueryParseContext.hpp"
#include "factDB/queryc/queryDispatcher/compiletime/QueryImplementationBenchmark.hpp"
#include "factDB/queryc/queryDispatcher/compiletime/QueryImplementationGenerator.hpp"
#include "factDB/queryc/queryDispatcher/runtime/QueryDispatcher.hpp"
#include "factDB/util/CommandLine.hpp"
#include "factDB/util/DatabaseLoadUtil.hpp"
#include "factDB/util/EnumOption.hpp"
#include <factDB/infra/Setting.hpp>
#include <factDB/queryc/ExecutionMode.hpp>
#include <filesystem>
#include <iostream>
#include <limits>
#include <ranges>
#include <fmt/format.h>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::artificial;
// ---------------------------------------------------------------------------------------------------
using BenchmarkTypeOption = commandLine::EnumOption<BenchmarkType, &benchmarkTypeParser>;
using BenchExecutionModeOption = commandLine::EnumOption<BenchExecutionMode, &benchExecutionModeParser>;
// ---------------------------------------------------------------------------------------------------
struct Options : public commandLine::CommandLine {
   commandLine::Option<bool> parallel;
   commandLine::Option<bool> help;
   commandLine::Option<unsigned> warmups;
   commandLine::Option<unsigned> runs;
   commandLine::Option<BenchExecutionMode, BenchExecutionModeOption> mode{BenchExecutionMode::Graphviz};
   commandLine::Option<BenchmarkType, BenchmarkTypeOption> type;
   commandLine::Option<bool> kuzu;
   commandLine::Option<bool> generateTable;
   commandLine::Option<bool> runAll;

   commandLine::Option<bool> bottomInsert;

   // Only used by the pipes* benchmarks.
   commandLine::Option<bool> validate;
   commandLine::Option<size_t> joins;
   commandLine::Option<size_t> rows{1'000'000};
   commandLine::Option<size_t> domain{100'000};
   commandLine::Option<size_t> maxResult{std::numeric_limits<size_t>::max()};
   commandLine::Option<bool> htv;
   commandLine::Option<bool> htv_lazy;

   // Only used by the chains* benchmarks.
   commandLine::Option<std::string> spec;
   commandLine::Option<bool> outputSink;
   commandLine::Option<std::string> sinkColumns;
   commandLine::Option<bool> peakMemory;
   commandLine::Option<bool> collapsing;
   commandLine::Option<bool> unchained;

   Options() : CommandLine("benchCE", "[options] [args]") {
      add(help).longName("help").description("Print this help message.");
      add(parallel).shortName('p').longName("parallel").description("Parallel Execution");
      add(warmups).shortName('w').longName("warmups").description("Number of warmup runs");
      add(runs).shortName('r').longName("runs").description("Number of measured runs");
      add(mode).shortName('m').longName("mode").description("Execution Mode: " + benchExecutionModeParser.parserDescription()).hasDefaultValue();
      add(bottomInsert).shortName('b').longName("bottomInsert").description("Do bottom Insert.");
      add(generateTable).shortName('g').longName("generateTable").description("Generates the input tables.");
      add(runAll).shortName('a').longName("runAll").description("Runs all benchmarks.");
      add(htv).shortName('h').longName("hashtable_filter").description("Use hashtable f-iterator view");
      add(htv_lazy).shortName('l').longName("hashtable_fiter").description("Use lazy hashtable f-iterator view (requires h to be set).");

      add(type).shortName('t').longName("type").description("Benchmark Type: " + benchmarkTypeParser.parserDescription());
      add(kuzu).longName("kuzu").description("Generate Bash Skript for queries");

      add(validate).shortName('v').longName("validate").description("Validate the query result. Must be passed while the queries are generated, the expected size is baked into the generated code.");
      add(joins).shortName('j').longName("joins").description("pipes*: number of sibling relations N (default 2 for pipesFanout, 6 for pipesJoins).");
      add(rows).longName("rows").description("pipes*: rows per table.").hasDefaultValue();
      add(domain).longName("domain").description("pipes*: value domain; the mean fan-out is rows/domain.").hasDefaultValue();
      add(maxResult).longName("maxResult").description("pipes*, chains*: skip configurations whose result exceeds this.").hasDefaultValue();
      add(spec).longName("spec").description("chains: the configuration, {L|P}<fanout>[-m<share>](-{ti|tr|bi}<fanout>{s|c|k})*, e.g. L16-ti1s-bi4s, L16-tr16s or L8-tr8k (bench/chains/ChainsSpec.hpp). --rows sets |S|.");
      add(peakMemory).longName("peakMemory").description("Record the OS peak RSS per pipeline part (VmHWM, reset at every part border), as benchAll --peakMemory.");
      add(outputSink).shortName('o').longName("outputSink").description("chains*: enumerate every result tuple over all columns into a count and a checksum instead of count(*).");
      add(collapsing).shortName('k').longName("collapsing").description("Generate bottom inserts with Collapsing: one lower list per join key instead of one per element (codegen.factorized.shareBottomInsertLists on; the file name gets `k`), as benchAll -k. Off without it.");
      add(unchained).shortName('u').longName("unchained").description("Generate the joins with UnchainedHashTable (entries contiguous per slot) instead of ChainingHashTable (codegen.unchainedHashTable; the file name gets `u`). Not together with -k (Collapsing). As benchAll -u.");
      add(sinkColumns).longName("sinkColumns").description("chains* with -o: only the columns of these scans (comma-separated aliases, e.g. s) go into the sink; the query name gets _cols_<aliases>.");
   }
};
// ---------------------------------------------------------------------------------------------------
ExecutionModeConfig setMode(const Options& options) {
   SettingBase::getSetting<bool>("codegen.pregenerateQueries")->set(true);
   auto config = getExecutionModeConfig(options.mode.get());
   // the header is centered in a field of 33 characters
   std::cout << std::string(36, '-') << fmt::format("{:^33}", config.header) << std::string(39, '-') << std::endl;
   SettingBase::getSetting<queryc::ExecutionMode>("codegen.executionMode")->set(config.execution);
   SettingBase::getSetting<bool>("codegen.cacheCountStar")->set(config.cacheCountStar);
   // The same list type benchAll's CodegenFactorized sets (bench/bench.cpp), so the microbenchmarks measure the code the
   // CE runs measure. The default (Auto) turns every list that needs a lock into a TbbConcurrentVector, and Collapsing
   // (shared bottom-insert lists) needs a FastDeque.
   if (config.execution == queryc::ExecutionMode::CodegenFactorized)
      SettingBase::getSetting<infra::list::ListTypeEnum>("codegen.factorized.listType")->set(infra::list::FastDequeEnum);
   return config;
}
// ---------------------------------------------------------------------------------------------------
void runBenchmarks(queryc::ExecutionMode execution, Database& db) {
   factDB::queryc::QueryDispatcher::runBenchmarks(execution, db);
}
// ---------------------------------------------------------------------------------------------------
/// Generates or runs one query; `suffix` is appended to its name, `requiredColumns` are what the root consumes.
/// Templated on the generator so DataGen, PipesDataGen and ChainsDataGen can drive it; it only needs write(),
/// shuffle(), getLoadPath() and getOutPath().
template <class Data>
void executeQuery(Database& db, Data& data, QueryTrees::ReturnType& query, bool pregen, std::ostream* queriesSkript, std::string_view suffix, const OrderedIUSet& requiredColumns) {
   data.write();
   data.shuffle();
   DatabaseLoadUtil::loadTablePaths(db, data.getLoadPath());
   auto& [tree, queryname] = query;

   std::string fullQueryName = queryname + std::string(suffix);
   auto ts = SettingBase::getSetting<std::string>("queryname")->setTemporary(fullQueryName);
   std::cerr << "queryname: " << queryname << std::endl;
   if (pregen) {
      auto& querynameFilter = *SettingBase::getSetting<std::string>("queryname.filter");
      // The dispatcher matches the filter with regex_search, so a bare name would also run every registered query it
      // is a prefix of (chains_r1000000_L16 -> ..._L16_ti1s), against this query's data.
      querynameFilter.set(fmt::format("^{}$", fullQueryName));
      auto executionModeSetting = SettingBase::getSetting<queryc::ExecutionMode>("codegen.executionMode");
      auto printQueryname = factDB::SettingBase::getSetting<bool>("queryname.print")->setTemporary(false);
      runBenchmarks(executionModeSetting->get(), db);
   } else {
      queryc::QueryParseContext context(db);
      context.compileAndExecute(std::move(tree), requiredColumns, db, std::cout, false, false);
   }

   if (queriesSkript != nullptr)
      *queriesSkript << fmt::format("execute_query {} .{}", queryname, data.getOutPath()) << std::endl;
}
// ---------------------------------------------------------------------------------------------------
/// The artificial benchmarks name a query after its join mode and consume no columns at the root.
template <class Data>
void executeQuery(Database& db, Data& data, QueryTrees::ReturnType& query, bool pregen, std::ostream* queriesSkript, algebra::JoinMode joinMode) {
   executeQuery(db, data, query, pregen, queriesSkript, joinMode == algebra::JoinMode::TopInsert ? "ti" : "bi", {});
}
// ---------------------------------------------------------------------------------------------------
/// One configuration of the pipeline microbenchmark.
///
/// The expected result size doubles as the runnability check: when it does not fit into 64 bits the
/// count(*) of the generated code would overflow too, so the configuration is skipped rather than run
/// and silently mismeasured.
void runPipesConfig(Database& db, const Options& options, size_t rows, size_t domain, size_t joins, bool pregen, std::ostream* queriesSkript, algebra::JoinMode joinMode) {
   PipesDataGen data(rows, domain);
   auto expected = data.expectedCount(joins);
   if (!expected || *expected > options.maxResult.get()) {
      std::cerr << fmt::format("pipes: SKIPPING rows={} domain={} joins={}: result size {}", rows, domain, joins,
                               expected ? fmt::format("{} exceeds --maxResult {}", *expected, options.maxResult.get()) : "does not fit into 64 bits")
                << std::endl;
      return;
   }
   std::cerr << fmt::format("pipes: rows={} domain={} fanout={} joins={} expected={}", rows, domain, rows / domain, joins, *expected) << std::endl;

   // Read by CodegenExpanded at *generation* time and baked into the generated code, so -v has to be
   // passed for the generating run, not only for the executing one.
   auto rs = SettingBase::getSetting<size_t>("resultsize")->setTemporary(*expected);

   auto query = PipesQueryTrees::genFanout(db, joins, joinMode);
   std::get<1>(query) = fmt::format("{}_fo{}", std::get<1>(query), rows / domain);
   executeQuery(db, data, query, pregen, queriesSkript, joinMode);
}
// ---------------------------------------------------------------------------------------------------
/// One configuration of the chain microbenchmark; skipped like runPipesConfig when the result is too large.
void runChainsConfig(Database& db, const Options& options, const chains::ChainsSpec& spec, bool pregen, std::ostream* queriesSkript) {
   chains::ChainsDataGen data(spec);
   auto expected = data.expectedCount();
   if (!expected || *expected > options.maxResult.get()) {
      std::cerr << fmt::format("chains: SKIPPING {}: result size {}", spec.queryName(),
                               expected ? fmt::format("{} exceeds --maxResult {}", *expected, options.maxResult.get()) : "does not fit into 64 bits")
                << std::endl;
      return;
   }
   // Read at generation time and baked into the generated code, as for pipes.
   auto rs = SettingBase::getSetting<size_t>("resultsize")->setTemporary(*expected);

   std::vector<std::string> sinkAliases;
   for (auto part : std::views::split(std::string_view(options.sinkColumns.get()), ','))
      if (!part.empty()) sinkAliases.emplace_back(part.begin(), part.end());
   auto query = chains::genChainsQuery(db, spec, options.outputSink.get(), sinkAliases);
   std::cerr << fmt::format("chains: {} spec={} expected={}", query.queryname, spec.toString(), *expected) << std::endl;
   QueryTrees::ReturnType tree{std::move(query.tree), query.queryname};
   executeQuery(db, data, tree, pregen, queriesSkript, "", query.requiredColumns);
}
// ---------------------------------------------------------------------------------------------------
/// Runs every spec of a sweep; the rows come from --rows.
void runChainsSweep(Database& db, const Options& options, const std::vector<std::string>& specs, bool pregen, std::ostream* queriesSkript) {
   for (const auto& text : specs) {
      std::string error;
      auto spec = chains::ChainsSpec::parse(text, options.rows.get(), &error);
      if (!spec) throw std::runtime_error(error);
      runChainsConfig(db, options, *spec, pregen, queriesSkript);
   }
}
// ---------------------------------------------------------------------------------------------------
void runBenchmark(BenchmarkType type, Database& db, const Options& options, bool pregen, std::ostream* queriesSkript, algebra::JoinMode joinMode) {
   auto run = [&](DataGen& data, QueryTrees::ReturnType& query) { executeQuery(db, data, query, pregen, queriesSkript, joinMode); };
   switch (type) {
      case BenchmarkType::growing1NoDups:
         for (size_t i = 10'000; i <= 200'000; i += 20'000) {
            auto data = DataGen::genDataNoDuplicates(i, 10'000, 20'000);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            run(data, query);
         }
         break;
      case BenchmarkType::diagonalUniform:
         for (size_t i = 10'000; i <= 200'000; i += 20'000) {
            auto data = DataGen::genUniformDistribution(i, i, i, 1000, 1000, 1000);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            run(data, query);
         }
         break;
      case BenchmarkType::diagonalZipf:
         for (size_t i : {100, 1000, 2000, 3000, 5000, 10'000, 15'000, 20'000}) {
            auto data = DataGen::genZipfDistribution(i, i, i, 100);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            run(data, query);
         }
         break;
      case BenchmarkType::scaleUniform: // benchmark for uniform plot which increases duplication
         for (size_t i = 2; i <= 50; i += 2) {
            size_t size = 100'000;
            size_t upper_bound = size / i;
            auto data = DataGen::genUniformDistribution(size, size, size, upper_bound, upper_bound, upper_bound);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            std::get<1>(query) = fmt::format("{}_{}", std::get<1>(query), i);
            run(data, query);
         }
         break;
      case BenchmarkType::scaleZipf:
         for (double i : {.1, .2, .3, .4, .5, .6, .7, .8, .9, 1., 2., 3., 4., 5., 6., 7., 8., 9., 10.}) {
            size_t size = 10'000;
            i /= 1000;
            size_t upper_bound = size / i;
            auto data = DataGen::genZipfDistribution(size, size, size, upper_bound);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            auto full_name = fmt::format("{}_{}", std::get<1>(query), i);
            std::replace(full_name.begin(), full_name.end(), '.', 'o');
            std::get<1>(query) = full_name;
            run(data, query);
         }
         break;
      case BenchmarkType::alphaZipf: // benchmark for Zipfian plot which scales alpha
         for (double i = 0.5; i <= 2; i += .1) {
            size_t size = 10'000;
            size_t upper_bound = 1'000'000;
            auto data = DataGen::genZipfDistribution(size, size, size, upper_bound, i);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            auto full_name = fmt::format("{}_{}", std::get<1>(query), i);
            std::replace(full_name.begin(), full_name.end(), '.', 'o');
            std::get<1>(query) = full_name;
            run(data, query);
         }
         break;
      case BenchmarkType::tradeoff:
         for (size_t i = 2; i <= 50; i += 2) {
            size_t size = 100'000;
            size_t upper_bound = size;
            auto data = DataGen::genUniformDistribution(size * i, size, size, upper_bound, upper_bound, upper_bound);
            auto query = QueryTrees::genJoinsLeftDeep(db, data, joinMode);
            std::get<1>(query) = fmt::format("{}_{}", std::get<1>(query), i);
            run(data, query);
         }
         break;
      case BenchmarkType::pipesFanout: {
         // The table size is fixed and the domain varies, so the mean fan-out of each sibling chain
         // goes 1, 5, 10, 20, 50 while the amount of data stays the same.
         size_t joins = !options.joins ? 2 : options.joins.get();
         for (size_t domain : {1'000'000u, 200'000u, 100'000u, 50'000u, 20'000u})
            runPipesConfig(db, options, options.rows.get(), domain, joins, pregen, queriesSkript, joinMode);
         break;
      }
      case BenchmarkType::pipesJoins: {
         // The data is fixed and the number of sibling chains varies.
         size_t maxJoins = !options.joins ? 6 : options.joins.get();
         for (size_t joins = 2; joins <= maxJoins; ++joins)
            runPipesConfig(db, options, options.rows.get(), options.domain.get(), joins, pregen, queriesSkript, joinMode);
         break;
      }
      case BenchmarkType::chains:
         if (!options.spec) throw std::runtime_error("chains: needs --spec");
         runChainsSweep(db, options, {options.spec.get()}, pregen, queriesSkript);
         break;
      case BenchmarkType::chainsBreakers: {
         // The chain crosses 0..4 breakers whose joins keep the result size.
         std::vector<std::string> specs;
         for (size_t fanout : {1, 4, 16, 64}) {
            std::string spec = fmt::format("L{}", fanout);
            for (size_t breakers = 0; breakers <= 4; ++breakers, spec += "-ti1s")
               specs.push_back(spec);
         }
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsBottomInsert: {
         // The tree holding the chain is inserted below p parents.
         std::vector<std::string> specs;
         for (size_t fanout : {1, 4, 16, 64})
            for (size_t parents : {1, 2, 4, 8})
               specs.push_back(fmt::format("L{}-bi{}s", fanout, parents));
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsCollapsing: {
         // One bottom-insert B ⋈ S: p parents (B tuples) and m S tuples per key, so shared bottom-insert lists
         // (Collapsing) have p - 1 copies of m tuples per key to save, and no hash chain lies below the inserted tuples.
         // m divides the 1M rows of the other sweeps; 5 and 10 are not powers of two, whose lists FastDeque
         // over-allocates by nearly 2x.
         std::vector<std::string> specs;
         for (size_t parents : {1, 2, 4, 5, 8, 10})
            for (size_t perKey : {1, 2, 4, 5, 8, 10})
               specs.push_back(fmt::format("P{}-m{}", parents, perKey));
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsNested: {
         // A chain over trees that hold a chain, then one breaker.
         std::vector<std::string> specs;
         for (size_t fanout : {1, 4, 16})
            for (size_t outer : {1, 4, 16})
               specs.push_back(fmt::format("L{}-ti{}s-ti1s", fanout, outer));
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsRequired: {
         // Control for chainsBreakers: the breakers' joins read the chain's column, so they need every chain element.
         std::vector<std::string> specs;
         for (size_t fanout : {1, 4, 16, 64}) {
            std::string spec = fmt::format("L{}", fanout);
            for (size_t breakers = 1; breakers <= 4; ++breakers)
               specs.push_back(spec += "-ti1c");
         }
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsUniform: {
         // The paper's redundancy matrix with one table shape: S, B and J all hold d tuples per value of the shared
         // key S.b = B.a, and every join is on it (`k`), so the plans read S^d, B^d, J^d. Rows: repeated work and
         // repeated storage, each as top-insert and bottom-insert (left input = build side):
         // J TI (B TI S), (B TI S) TI J, J BI (B TI S), B BI S. --rows must be a multiple of every d (4,032,000).
         std::vector<std::string> specs;
         for (auto pattern : {"L{0}-tr{0}k", "L{0}-ti{0}k", "L{0}-bi{0}k", "P{0}"})
            for (size_t d : {1, 4, 8, 12, 16})
               specs.push_back(fmt::format(fmt::runtime(pattern), d));
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
      case BenchmarkType::chainsRightDeep: {
         // One pipeline: S streams through B's and J's hashtables, so J's chain hangs next to B's under s.
         std::vector<std::string> specs;
         for (size_t fanout : {1, 4, 16, 64}) {
            for (size_t jFanout : {1, 4, 16, 64})
               specs.push_back(fmt::format("L{}-tr{}s", fanout, jFanout));
            for (size_t jFanout : {4, 16})
               specs.push_back(fmt::format("L{}-tr{}s-tr{}s", fanout, jFanout, jFanout));
         }
         runChainsSweep(db, options, specs, pregen, queriesSkript);
         break;
      }
   }
}
// ---------------------------------------------------------------------------------------------------
int main(int argc, char** argv) {
   SettingBase::getSetting<std::string>("schema.key")->set("artificial");
   Options options;
   bool parsed = options.parse(std::cout, argc, argv);

   if (options.help.get()) {
      options.showHelp(std::cout);
      return 0;
   }
   if (!parsed) return 1;
   if (!options.type) {
      std::cout << "NO MODE SPECIFIED, DO NOTHING" << std::endl;
      return 1;
   }

   auto type = options.type.get();
   bool isChains = type == BenchmarkType::chains || type == BenchmarkType::chainsBreakers || type == BenchmarkType::chainsBottomInsert ||
      type == BenchmarkType::chainsNested || type == BenchmarkType::chainsRequired || type == BenchmarkType::chainsRightDeep ||
      type == BenchmarkType::chainsCollapsing || type == BenchmarkType::chainsUniform;
   if (options.outputSink.get() && (!isChains || options.runAll.get())) {
      std::cout << "-o is only supported by the chains* benchmarks" << std::endl;
      return 1;
   }
   if (!options.sinkColumns.get().empty() && !options.outputSink.get()) {
      std::cout << "--sinkColumns needs -o" << std::endl;
      return 1;
   }
   if (isChains) SettingBase::getSetting<std::string>("schema.key")->set("chains");

   Database db = DatabaseCreationHelper::loadDatabase();

   bool fix = (options.runs.get() + options.warmups.get()) == 0;
   auto tmpRunWarmup = factDB::SettingBase::getSetting("run.warmup")->setTemporary(options.warmups.get());
   auto tmpRunRepeat = factDB::SettingBase::getSetting("run.repeat")->setTemporary(options.runs.get() + fix);
   auto tmpParallelFor = factDB::SettingBase::getSetting("codegen.parallelFor")->setTemporary(options.parallel.get());
   auto tmpParallelForTLS = factDB::SettingBase::getSetting("codegen.parallelFor.tls")->setTemporary(options.parallel.get());
   auto tmpUseTLS = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->setTemporary(options.parallel.get());
   auto tmpGenTables = factDB::SettingBase::getSetting("bench.artificial.generateData")->setTemporary(options.generateTable.get());
   auto tmpValResult = SettingBase::getSetting<bool>("codegen.validateResultSize")->setTemporary(options.validate.get());
   auto tmpOutputSink = SettingBase::getSetting<bool>("codegen.outputSink")->setTemporary(options.outputSink.get());
   auto tmpPeakMemory = SettingBase::getSetting<bool>("statistics.peakMemory")->setTemporary(options.peakMemory.get());
   auto tmpCollapsing = SettingBase::getSetting<bool>("codegen.factorized.shareBottomInsertLists")->setTemporary(options.collapsing.get());
   auto tmpUnchained = SettingBase::getSetting<bool>("codegen.unchainedHashTable")->setTemporary(options.unchained.get());
   SettingBase::getSetting<std::string>("opt.oracle.path.db")->set(CURRENT_SRC_DIR "/factDB/gen/estimates_artificial.db");
   bool pregen = setMode(options).pregen;
   auto joinMode = options.bottomInsert.get() ? algebra::JoinMode::BottomInsert : algebra::JoinMode::TopInsert;

   if (!options.htv.get()) {
      SettingBase::getSetting("codegen.factorized.useHTV")->set(HTVMode::NONE);
   } else if (!options.htv_lazy.get()) {
      SettingBase::getSetting("codegen.factorized.useHTV")->set(HTVMode::HTV);
   } else {
      SettingBase::getSetting("codegen.factorized.useHTV")->set(HTVMode::LAZY);
   }

   std::unique_ptr<std::ofstream> queriesSkript;
   if (options.kuzu.get())
      queriesSkript = std::make_unique<std::ofstream>(fmt::format(CURRENT_SRC_DIR "/bench/artificial/dbms/{}_queries.sh", benchmarkTypeParser.output(type)));

   if (options.runAll.get())
      for (auto runAllType : runAllTypes)
         runBenchmark(runAllType, db, options, pregen, queriesSkript.get(), joinMode);
   // growing1NoDups is not part of -a, so it still has to be run explicitly
   if (!options.runAll.get() || type == BenchmarkType::growing1NoDups)
      runBenchmark(type, db, options, pregen, queriesSkript.get(), joinMode);

   if (options.kuzu.get())
      queriesSkript->close();
   try {
      queryc::QueryImplementationGenerator qg;
   } catch (std::runtime_error& e) {
      std::cerr << "Did not create updated query file, because: " << e.what() << std::endl;
   }
}
// ---------------------------------------------------------------------------------------------------
