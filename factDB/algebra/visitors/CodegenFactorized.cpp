#include "factDB/algebra/visitors/CodegenFactorized.hpp"
#include "factDB/Database.hpp"
#include "factDB/algebra/Count.hpp"
#include "factDB/algebra/InnerJoin.hpp"
#include "factDB/algebra/Print.hpp"
#include "factDB/algebra/Selection.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/algebra/translator/TimingTranslator.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenerateTree.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/fnode/ListTypes.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/ir/Lower.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <cstdlib>
#include <optional>
#include <sstream>
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
using HTT = factDB::algebra::HashTableTranslator;
// ---------------------------------------------------------------------------------------------------
static constexpr auto listTypeParser = settinghelper::makeEnumParser(
   std::tuple{infra::list::ListTypeEnum::ChunkedList, "ChunkedList", 'C'},
   std::tuple{infra::list::ListTypeEnum::LinkedList, "LinkedList", 'l'},
   std::tuple{infra::list::ListTypeEnum::TbbConcurrentVector, "TbbConcurrentVector", 'c'},
   std::tuple{infra::list::ListTypeEnum::InlineConcurrentVector, "InlineConcurrentVector", 'i'},
   std::tuple{infra::list::ListTypeEnum::TLSDequeList, "TLSDeque", 't'},
   std::tuple{infra::list::ListTypeEnum::TLFastDequeList, "TLSDeque", 'f'},
   std::tuple{infra::list::ListTypeEnum::TbbTLFastDequeList, "TLSDeque", 'F'},
   std::tuple{infra::list::ListTypeEnum::STLVector, "StlVector", 'd'},
   std::tuple{infra::list::ListTypeEnum::Auto, "Auto", 'a'});
// ---------------------------------------------------------------------------------------------------
static constexpr auto htvModeParser = settinghelper::makeEnumParser(
   std::tuple{HTVMode::NONE, "None", 'N'},
   std::tuple{HTVMode::HTV, "HTV", 'H'},
   std::tuple{HTVMode::LAZY, "LAZY", 'L'});
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<factDB::infra::list::ListTypeEnum> factorizedList("codegen.factorized.listType", infra::list::Auto, &listTypeParser);
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<bool> factorizedTLSList("codegen.factorized.tlsBase", true);
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<bool> factorizedIUsFirst("codegen.factorized.iusFirst", true);
static factDB::Setting<bool> factorizedSizePerList("codegen.factorized.sizePerList", true);
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<bool> tlsHashtable("codegen.hashtable.tls", true);
static factDB::Setting<bool> cacheCountStar("codegen.cacheCountStar", true);
static factDB::Setting<bool> naiveMerge("codegen.factorized.naiveMerge", false);
// Which generator emits the FactorizedTable<N> structs: the IR-based one (factDB/newftree/gen, default) or the
// visitor-based one (factDB/newftree/generator).
static factDB::Setting<bool> useIRGenerator("codegen.factorized.useIRGenerator", true);
static factDB::Setting<HTVMode> useHTV("codegen.factorized.useHTV", HTVMode::HTV, &htvModeParser);
// Whether TopInsert hashtables keep the size slot for count caches (FTreeUtil::hashtableValueHasSizeSlot). The
// visitor-based generator gives it to every hashtable, the IR-based one only where a ChainList over the hashtable reads
// it (LAZY, gen::sizeSlotBuilds). With false there is no slot and no hashtable count cache.
static factDB::Setting<bool> useHTVCache("codegen.factorized.useHTVCache", true);
static factDB::Setting<bool> inlinedList("codegen.factorized.inline", true);
// Whether a top-insert pipeline appends through the HandleStorage cache: one row per distinct top-tree position,
// children inserted only into a freshly appended node, hashtable filled in a pass after the pipeline. Without it, every
// probe match copies the top tree's path. Off for the visitor-based generator's NONE mode, which has no such cache.
static bool useAppendCache() { return useHTV.get() != HTVMode::NONE || useIRGenerator.get(); }
// Collapsing: build elements of a bottom insert with equal join key share one lower list (IR-based generator only).
// ChainingHashTable::finalizeGrouped groups the entries by key after the build, so a probe tuple is appended once per
// key instead of once per element. Read through factDB::sharesBottomInsertLists(), which also needs a FastDeque list
// type.
[[maybe_unused]] static factDB::Setting<bool> shareBottomInsertLists("codegen.factorized.shareBottomInsertLists", false);
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
bool sharesBottomInsertLists(const InnerJoin& join) {
   if (join.getJoinMode() != JoinMode::BottomInsert || !useIRGenerator.get() || !factDB::sharesBottomInsertLists())
      return false;
   // A semi join appends a probe tuple below one element only; a shared list would hand it to every element of the key.
   if (join.getJoinType() != JoinType::Inner)
      throw std::logic_error("shareBottomInsertLists: bottom insert " + std::to_string(join.getOperatorId()) + " is not an inner join");
   return true;
}
// ---------------------------------------------------------------------------------------------------
// Whether `join`'s hashtable stores its build-side iterator with the size slot, `std::tuple<size_t, Iterator>`: only a
// TopInsert's, and only where FTreeUtil::hashtableValueHasSizeSlot grants it. Every insert into and read of the
// hashtable asks this, so they agree with its type (getHashTableTranslator).
bool hashtableHasSizeSlot(const InnerJoin& join, FactorizedTreeDeriver& ftStorage) {
   return join.getJoinMode() == JoinMode::TopInsert && FTreeUtil::hashtableValueHasSizeSlot(*ftStorage.getFTree(*join.getLeftChild()).getMergingIterator());
}
// ---------------------------------------------------------------------------------------------------
// The value a TopInsert's hashtable stores for its build iterator `iterator` (an expression naming it): the iterator
// moved in, or converted to its PinnedIterator where the hashtable's value type is one, and wrapped with the size slot
// where the hashtable has one. The conversion is explicit so that a scan iterator never becomes a stored one by
// accident.
FWContainer storedValue(const InnerJoin& join, FactorizedTreeDeriver& ftStorage, FWContainer iterator) {
   const FIterator& build = *ftStorage.getFTree(*join.getLeftChild()).getMergingIterator();
   FWContainer value = FTreeUtil::hashtableValueIsPinned(build) ? fw::lc(FTreeUtil::getQualifiedStoredIteratorName(build), "(", std::move(iterator), ")") : fw::lc("std::move(", std::move(iterator), ")");
   return hashtableHasSizeSlot(join, ftStorage) ? fw::lc("{0, ", std::move(value), "}") : std::move(value);
}
// ---------------------------------------------------------------------------------------------------
// utility function to get the hashtable type
// ---------------------------------------------------------------------------------------------------
HashTableTranslator getHashTableTranslator(const InnerJoin& join, FactorizedTreeDeriver& ftStorage) {
   FWContainer htValueType;
   auto genTypeTuple = HTT::genTypeTuple(HTT::getLeftKeys(join));
   auto htName = fw::fmt("hashtable{}", join.getOperatorId());

   const FTree& ftn = ftStorage.getFTree(join);
   const FTree& leftFtn = ftStorage.getFTree(*join.getLeftChild());

   switch (join.getJoinMode()) {
      case JoinMode::TopInsert: {
         // store new tree in HT
         auto& iterToUse = *leftFtn.getMergingIterator();
         if (hashtableHasSizeSlot(join, ftStorage)) {
            return {std::move(htName), std::move(genTypeTuple),
                    fw::lc("std::tuple<size_t, ", FTreeUtil::getQualifiedStoredIteratorName(iterToUse), ">")};
         } else {
            return {std::move(htName), std::move(genTypeTuple), FTreeUtil::getQualifiedStoredIteratorName(iterToUse)};
         }
      }
      case JoinMode::BottomInsert:
         // store insert handle in HT.
         return {std::move(htName), std::move(genTypeTuple), FTreeTranslator(ftn).getInsertHandleType()};
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
enum FTreeStage { Before,
                  After };
// ---------------------------------------------------------------------------------------------------
// utility function to get the correct hahtable type (and corresponding translator)
// ---------------------------------------------------------------------------------------------------
FTreeTranslator getFTreeTranslator(const InnerJoin& join, FactorizedTreeDeriver& ftStorage, FTreeStage stage) {
   if (stage == Before) {
      auto& leftFTN = ftStorage.getFTree(*join.getLeftChild());
      return FTreeTranslator{leftFTN, fw::lc("fti", join.getOperatorId(), "before")};
   } else {
      auto& ftn = ftStorage.getFTree(join);
      return FTreeTranslator(ftn, fw::lc("fti", join.getOperatorId(), "after"));
   }
}
// ---------------------------------------------------------------------------------------------------
// One report line for a real tree: `treesize <tree id> <tuples> <own> <shared> <IUs> <node>:<entries>...`. Scan trees
// (their rows stay in the base table) and views (they store nothing) have no stored values and get none.
std::optional<std::string> treeSizeLine(const FTreeTranslator& fti) {
   const FTree& tree = fti.getFTree();
   if (tree.isComposedTree() || tree.getRootNode().getChildren().empty())
      return std::nullopt;
   std::stringstream ss;
   FileWriter(ss) << fw::fmt("{{ auto v = {0}.storedValues(); out_stream << \"treesize {1} \" << {2} << ' ' << v.own << ' ' << v.shared << ' ' << {3}::storedIUs; "
                             "for (auto [node, entries] : v.entries) out_stream << ' ' << node << ':' << entries; out_stream << std::endl; "
                             "if (v.tuples != {2}) out_stream << \"treesize-inconsistent {1} \" << v.tuples << std::endl; }}",
                             fti.name(), tree.getRootNode().getNodeId(), fti.size(), fti.classname());
   return ss.str();
}
// ---------------------------------------------------------------------------------------------------
// Whether the pipeline starting at `op` ends in the query's sink: every operator above passes its tuples on (a
// selection, or a TopInsert join probed from its right child) up to the Count or Print.
bool feedsSink(const Operator& op) {
   for (const Operator* cur = &op; const Operator* next = cur->getConsumer(); cur = next) {
      if (next->getType() == Operator::Count || next->getType() == Operator::Print) return true;
      if (Selection::dynCast(next)) continue;
      const InnerJoin* join = InnerJoin::dynCast(next);
      if (!join || join->getJoinMode() != JoinMode::TopInsert || join->getRightChild().get() != cur) return false;
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
// utility function to generate parallel for; `grain` overrides codegen.chunkSize
// ---------------------------------------------------------------------------------------------------
void genFor(FileWriter& out, FWContainer size, FWContainer increments, auto consume, auto body, std::optional<size_t> grain = std::nullopt) {
   auto& parallelFor = *SettingBase::getSetting<bool>("codegen.parallelFor");
   bool usePool = factDB::SettingBase::getSetting<bool>("codegen.threadPool")->get();
   size_t chunkSize = grain.value_or(SettingBase::getSetting<size_t>("codegen.chunkSize")->get());
   FWContainer incrementsList = increments.isNOP() ? fw::nop() : fw::lc(", ", increments);

   if (parallelFor.get()) {
      if (usePool) {
         out << fw::fmt("pool.parallelFor(factDB::BlockedRange(0, {}, {}), [&](factDB::BlockedRange range) {{", size, chunkSize) << fw::endl();
      } else {
         out << fw::fmt("tbb::parallel_for(tbb::blocked_range<size_t>(0, {}, {}), [&](tbb::blocked_range<size_t> range) {{", size, chunkSize) << fw::endl();
      }
      out << "[[maybe_unused]] size_t range_begin = range.begin();" << fw::endl();
      consume();
      out << fw::fmt("  for (auto idx = range.begin(); idx < range.end(); idx++{}) {{", incrementsList) << fw::endl();
   } else {
      out << "range_begin = 0;" << fw::endl();
      consume();
      out << fw::fmt("for (size_t idx = 0; idx != {}; ++idx{}) {{", size, incrementsList) << fw::endl();
   }
   body();

   out << "  }" << fw::endl();
   if (parallelFor.get())
      out << "});" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // anonymous namespace
// ---------------------------------------------------------------------------------------------------
// prepare phase: generate the required f-trees with the tree-deriver.
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitPrepare(const Stage s, const Count& op) {
   tree_deriver_.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitPrepare(const Stage s, const Print& op) {
   tree_deriver_.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitPrepare(const Stage s, const InnerJoin& op) {
   tree_deriver_.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitPrepare(const Stage s, const TableScan& op) {
   CodegenExpanded::visitPrepare(s, op);
   tree_deriver_.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::addHeaders() {
   for (const auto& header : GenerateFTree::getRequiredHeaders())
      out.addInclude(header);
   out.addInclude("iostream"); // required for printing statistics
   out.addInclude("factDB/newftree/templates/ReferenceIterator.hpp");
   if (useIRGenerator.get())
      out.addInclude("factDB/newftree/templates/NodeCursor.hpp");
   CodegenExpanded::addHeaders();
}
// ---------------------------------------------------------------------------------------------------
std::string CodegenFactorized::execMode() {
   bool naive = factDB::SettingBase::getSetting<bool>("codegen.factorized.naiveMerge")->get();
   return naive ? "CodegenFactorizedNaive" : "CodegenFactorized";
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::open() {
   CodegenExpanded::open();
   if (useIRGenerator.get()) {
      gen::EmitState state;
      state.mode = useHTV.get();
      // Every tree of the query first: whether a hashtable has the size slot depends on the ChainLists of all of them
      // (gen::sizeSlotBuilds), and the first tree emitted that names the hashtable already spells its type.
      tree_deriver_.forEachRootTree([&state](const FTree& tree) { ir::lowerInto(state.program, tree); });
      state.res.emplace(state.program, state.mode);
      queryStats.storedChainLists = queryStats.treesWithChainLists = 0;
      for (const ir::IRTree& irTree : state.program.trees) {
         if (irTree.isComposed)
            continue;
         long chainLists = 0;
         for (const auto& [ref, nodeLayout] : state.res->layout(irTree.self))
            chainLists += nodeLayout.kind == ir::IRLayout::Kind::ChainList;
         queryStats.storedChainLists += chainLists;
         queryStats.treesWithChainLists += chainLists > 0;
      }
      for (const ir::IRTree& irTree : state.program.trees)
         for (const ir::IRIterator& iter : irTree.iterators)
            if (iter.origin)
               requiresBelowRoot[iter.origin] = std::ranges::any_of(iter.required, [&](ir::NodeRef node) { return node != irTree.root; });
      FTreeUtil::setSizeSlotBuilds(gen::sizeSlotBuilds(*state.res, state.mode));
      FTreeUtil::setPinnedBuilds(gen::pinnedBuilds(state.program));
      gen::declcheck::begin();
      tree_deriver_.genRootTrees(out, [&state](const FTree& tree, FileWriter& stream) {
         gen::genStruct(state, tree, stream);
      });
      gen::declcheck::end();
      ir::endQueryChainOwners();
   } else {
      if (SettingBase::getSetting<bool>("codegen.reportTreeSizes")->get())
         throw std::logic_error("codegen.reportTreeSizes needs the new generator (codegen.factorized.useIRGenerator)");
      tree_deriver_.genRootTrees(out);
   }
}
// ---------------------------------------------------------------------------------------------------
// Called at every loop a pipeline runs over a factorized tree: a bottom insert's pass over its after-tree, a top
// insert's probe over its view, a top insert's hashtable fill pass, a bottom insert's build over a merged tree's
// children. A table scan's pipeline iterates a one-node scan tree, which has nothing below its root.
void CodegenFactorized::notePipelineIterator(const FIterator& iterator, const Operator& starter, bool fillPass, bool feedsSink) {
   if (!useIRGenerator.get())
      return;
   auto it = requiresBelowRoot.find(&iterator);
   if (it == requiresBelowRoot.end())
      throw std::logic_error("query-stats: a pipeline iterates with iterator " + std::to_string(iterator.getIteratorID()) + ", which the IR has not lowered");
   if (it->second)
      requiringPipelines[{&starter, fillPass}] = feedsSink;
}
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::close() {
   // One line a script can collect per query: the joins, the collapsed bottom inserts, the chain references in stored
   // trees. corollaryClass says whether an operator requires a node below the root of the f-tree its pipeline iterates:
   // `linear` if none does (stored trees and hash tables are linear in the database size), `final` if only pipelines
   // feeding the sink do, `breaker` otherwise. requiringPipelines counts the pipelines that do. IR-based generator only
   // (`-` and -1 otherwise).
   std::string corollaryClass = "-";
   long requiring = -1;
   if (useIRGenerator.get()) {
      requiring = static_cast<long>(requiringPipelines.size());
      bool breaker = std::ranges::any_of(requiringPipelines, [](const auto& pipeline) { return !pipeline.second; });
      corollaryClass = requiringPipelines.empty() ? "linear" : breaker ? "breaker" :
                                                                         "final";
   }
   out << fw::fmt("// query-stats: topInserts={} bottomInserts={} collapsedBottomInserts={} storedChainLists={} treesWithChainLists={} corollaryClass={} requiringPipelines={}", queryStats.topInserts, queryStats.bottomInserts, queryStats.collapsedBottomInserts, std::to_string(queryStats.storedChainLists), std::to_string(queryStats.treesWithChainLists), corollaryClass, std::to_string(requiring))
       << fw::endl();
   CodegenExpanded::close();
}
// ---------------------------------------------------------------------------------------------------
// Table scan: iterate and reinterpret the flat tuples from the base tables
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitProduce(const TableScan& tableScan) {
   auto& ftree = tree_deriver_.getFTree(tableScan);
   auto* iteratorType = ftree.getMergingIterator();
   if (iteratorType == nullptr)
      iteratorType = &ftree.getIterators().front();

   auto& timePipeline = *SettingBase::getSetting<bool>("time.pipeline");

   auto tableRef = fw::lc("table_", tableScan.getAlias());
   TimingTranslator timer(fw::lc("table_", tableScan.getAlias()));
   out << fw::fmt("auto& {} = static_cast<const tables::{}&>(database.getTable({})).data;", tableRef, database.getSchema(tableScan.getTable()).name, tableScan.getTable()) << fw::endl()
       << fw::fmt("[[maybe_unused]] auto elements{} = {}.size();", tableScan.getOperatorId(), tableRef) << fw::endl()
       << timer.start() << fw::endl_non_empty()
       << fw::condition(timePipeline.get(), fw::fmt("auto start_execution_{} = std::chrono::steady_clock::now();", tableRef)) << fw::endl_non_empty();

   out << fw::context_switch() << fw::endl();
   tableScan.consumerConsume(ConsumeStage::Prepare, *this);
   out << fw::context_switch() << fw::endl()
       << recorderTime() << fw::endl();

   genFor(
      out, fw::lc(tableRef, ".size()"), fw::nop(), [&]() { tableScan.consumerConsume(ConsumeStage::TLSPrepare, *this); }, [&]() {
      FIteratorTranslator iteratorTranslator(*iteratorType);
      out << fw::fmt("  [[maybe_unused]] auto {} = {}::fromTblIterator({}[idx].toFIterator());", iteratorTranslator.name(), iteratorTranslator.getQualifiedIteratorName(), tableRef) << fw::endl()
          << fw::fmt("auto& [{}] = {}[idx].tuple;", fw::iter(tableScan.collectIUs()), tableRef) << fw::endl()
          << fw::endl();

      out << fw::context_switch() << fw::endl();
      tableScan.consumerConsume(ConsumeStage::BeforeLoop, *this);
      out << fw::context_switch() << fw::endl();
      tableScan.consumerConsume(ConsumeStage::InLoop, *this);
      out << fw::context_switch() << fw::endl();
      tableScan.consumerConsume(ConsumeStage::AfterLoop, *this);
      out << fw::context_switch() << fw::endl(); });
   out << timer.end() << fw::endl_non_empty()
       << timer.print(fw::lc("std::cout"));
}
// ---------------------------------------------------------------------------------------------------
// generate infra structure for the joins and produce input pipelines.
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitProduce(const InnerJoin& join) {
   if (join.getJoinMode() == JoinMode::BottomInsert) {
      ++queryStats.bottomInserts;
      queryStats.collapsedBottomInserts += sharesBottomInsertLists(join);
   } else if (join.getJoinMode() == JoinMode::TopInsert) {
      ++queryStats.topInserts;
   }
   FTreeTranslator ftiBefore = getFTreeTranslator(join, tree_deriver_, Before);
   FTreeTranslator ftiAfter = getFTreeTranslator(join, tree_deriver_, After);
   HashTableTranslator hashtable = getHashTableTranslator(join, tree_deriver_).expecting(join.leftRequiredTuples);

   assert(!handleStorage.containsPipeline(join));
   handleStorage[join] = FHandle("handle", join.getOperatorId());

   out << "// gen new join :begin:" << fw::endl();

   if (join.getJoinMode() == JoinMode::BottomInsert) {
      out << ftiAfter.instance() << fw::sendl()
          << "[[maybe_unused]]" << ftiBefore.instance() << fw::sendl();
   } else {
      out << "[[maybe_unused]]" << ftiBefore.instance() << fw::sendl();
   }

   out << hashtable.instance() << fw::endl()
       << fw::context_switch() << fw::endl();

   join.getLeftChild()->produce(*this);

   // With the append cache the hashtable is filled in a pass over the finished tree: one entry per position of the
   // merging iterator, i.e. per element of the nodes holding the join key, never per flat tuple of the left pipeline.
   if (auto* leftJoin = InnerJoin::dynCast(join.getLeftChild().get()); useAppendCache() && join.getJoinMode() == JoinMode::TopInsert && leftJoin != nullptr && leftJoin->getJoinMode() == JoinMode::TopInsert) {
      // HTV/LAZY: the per-node append cache can leave a tree with few roots holding many children each, which the
      // default grain would turn into a few large tasks. TBB's default partitioner treats grain as the split limit, so
      // grain 1 splits only where threads run out of work.
      size_t chunkSize = useHTV.get() == HTVMode::NONE ? SettingBase::getSetting<size_t>("codegen.chunkSize")->get() : 1;
      auto childIterator = ftiBefore.getMergingIteratorTranslator();
      notePipelineIterator(childIterator.iterator, join, true, false); // ends in this join's hashtable
      auto tlsLocalHT = tlsHashtable.get() ? fw::fmt("localHT{}", join.getOperatorId()) : fw::nop();
      auto hash = fw::fmt("hash{}", join.getOperatorId());
      auto keyType = storedValue(join, tree_deriver_, FWContainer("iterCopy"));
      out << fw::fmt("tbb::parallel_for(tbb::blocked_range<size_t>(0, {}.cl.size(), {}), [&](tbb::blocked_range<size_t> range) {{", ftiBefore.name(), chunkSize) << fw::endl()
          << fw::fmt("size_t rootIncs = range.begin();") << fw::endl()
          << hashtable.localEntries(tlsLocalHT) << fw::endl()
          << fw::fmt("for (auto {0} = {1}; rootIncs < range.end() && !{0}.isLast(); {0}.increment(rootIncs)) {{", childIterator.name(), childIterator.begin("range.begin()")) << fw::endl()
          << childIterator.dereferenceIUs() << fw::endl()
          << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
          << fw::fmt("auto iterCopy = {};", childIterator.name()) << fw::endl()
          << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), std::move(keyType), tlsLocalHT) << fw::endl()
          << fw::fmt("}}") << fw::endl()
          << "});" << fw::endl();
   }

   out << fw::context_switch() << fw::endl()
       << recorderTime() << fw::endl()
       << (sharesBottomInsertLists(join) ? hashtable.finalizeGrouped(fw::fmt("[&](auto& member, const auto* head) {{ {}.bindSharedList(member, head); }}", ftiAfter.name())) : hashtable.finalize())
       << fw::endl()
       // The finalize (with Collapsing's grouping pass) is a timed part of its own, separate from the next pipeline.
       << recorderTime() << fw::endl()
       << fw::context_switch() << fw::endl();

   join.getRightChild()->produce(*this);

   if (join.getJoinMode() == JoinMode::BottomInsert) {
      auto iterator = ftiAfter.getFrontIteratorTranslator();
      notePipelineIterator(iterator.iterator, join, false, feedsSink(join));
      if (!iterator.iterator.getRequiredNodeIDs().empty()) {
         out << fw::fmt("auto [elements{0}, bounds{0}] = {1};", join.getOperatorId(), iterator.iterableSize()) << fw::endl();
         std::stringstream ss;
         FileWriter(ss) << fw::fmt("{}::clearCachedIteratedTupleSize(fti{}after);", iterator.getQualifiedIteratorName(), join.getOperatorId());
         std::string clear = ss.str();
         clear.erase(clear.find_last_not_of(" \n") + 1);
         iterableSizedTrees.emplace_back(join.getOperatorId(), std::move(clear));
      }
      out << fw::context_switch() << fw::endl();
      join.consumerConsume(ConsumeStage::Prepare, *this);
      out << fw::context_switch() << fw::endl()
          << recorderTime() << fw::endl();
      auto body = [&]() {
         out << fw::popSeparator() << fw::context_switch() << fw::endl();
         join.consumerConsume(ConsumeStage::BeforeLoop, *this);
         out << fw::context_switch() << fw::endl();
         join.consumerConsume(ConsumeStage::InLoop, *this);
         out << fw::context_switch() << fw::endl();
         join.consumerConsume(ConsumeStage::AfterLoop, *this);
         out << fw::context_switch() << fw::endl();
      };

      out << fw::pushSeparator(",");
      if (iterator.iterator.getRequiredNodeIDs().empty()) {
         out << "{" << fw::endl()
             << fw::fmt("auto {0} = {1};", iterator.name(), iterator.begin()) << fw::endl();
         join.consumerConsume(ConsumeStage::TLSPrepare, *this);
         body();
         out << "}" << fw::endl();
      } else {
         // A tree can have few root positions carrying most of the output. In the pipeline feeding the sink, the
         // default grain would then leave one task enumerating everything.
         std::optional<size_t> grain = feedsSink(join) ? std::optional<size_t>(1) : std::nullopt;
         genFor(
            out, fw::lc("elements", join.getOperatorId()), fw::fmt("++{}", iterator.name()), [&]() {
            join.consumerConsume(ConsumeStage::TLSPrepare, *this);
            out << fw::fmt("auto {} = {};", iterator.name(), iterator.beginAt("range_begin", fw::fmt("bounds{}", join.getOperatorId()))) << fw::endl(); }, [&]() {
            out << fw::fmt("while ({0}.isSubtreeEmpty()) ++{0};", iterator.name()) << fw::endl()
                             << iterator.dereferenceIUs() << fw::endl();
            body(); }, grain);
      }
   }

   if (factDB::SettingBase::getSetting<bool>("codegen.validateResultSize")->get()) {
      if (join.getJoinMode() == JoinMode::BottomInsert) {
         std::stringstream ss;
         FileWriter(ss) << fw::fmt("out_stream << \"{} (oID: {}):\t\" << {} << std::endl;", ftiAfter.name(), ftiAfter.classname(), ftiAfter.size());
         mismatchDebugOutput.emplace_back(ss.str());
      }
      std::stringstream ss;
      FileWriter(ss) << fw::fmt("out_stream << \"{} (oID: {}):\t\" << {} << std::endl;", ftiBefore.name(), ftiBefore.classname(), ftiBefore.size());
      mismatchDebugOutput.emplace_back(ss.str());
   }

   if (factDB::SettingBase::getSetting<bool>("codegen.reportTreeSizes")->get()) {
      if (join.getJoinMode() == JoinMode::BottomInsert)
         if (auto line = treeSizeLine(ftiAfter))
            treeSizeOutput.emplace_back(std::move(*line));
      // A bottom-insert build side was filled as that join's fti<op>after; this join's fti<op>before stays empty.
      const auto* buildJoin = dynamic_cast<const InnerJoin*>(join.getLeftChild().get());
      if (!(buildJoin && buildJoin->getJoinMode() == JoinMode::BottomInsert))
         if (auto line = treeSizeLine(ftiBefore))
            treeSizeOutput.emplace_back(std::move(*line));
   }

   out << "// gen new join :end:" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// consume the input pipeline in a bottom-insert
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitConsumeBottomInsert(const ConsumeStage stage, const InnerJoin& join, const Operator* caller) {
   auto ftiBefore = getFTreeTranslator(join, tree_deriver_, Before);
   auto ftiAfter = getFTreeTranslator(join, tree_deriver_, After);

   auto childIterator = ftiBefore.getMergingIteratorTranslator();
   auto hash = fw::fmt("hash{}", join.getOperatorId());

   // get initial operator of pipeline
   const Operator& leftPipelineBreakerOperator = FindPipelineBreaker::getPipelineStarter(*join.getLeftChild());
   const InnerJoin* leftJoin = InnerJoin::dynCast(&leftPipelineBreakerOperator);

   auto tlsSettingSet = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   auto tlsLocalBefore = tlsSettingSet ? fw::fmt("{}local", ftiBefore.name()) : fw::nop();
   auto tlsLocalAfter = tlsSettingSet ? fw::fmt("{}local", ftiAfter.name()) : fw::nop();

   auto hashtable = getHashTableTranslator(join, tree_deriver_);
   if (caller == join.getLeftChild().get()) { // build phase, build the HT
      auto tlsLocalHT = tlsHashtable.get() ? fw::fmt("localHT{}", join.getOperatorId()) : fw::nop();
      // here we have to materialize the tree
      // i.e. we are in the current probe phase of the previous join and have to materialize the tuples correctly
      // i.e. we either have to create the new tree and push all children, or we have to create the new tree list and get all handles.
      if (leftJoin != nullptr && leftJoin->getJoinMode() == JoinMode::TopInsert) {
         assert(childIterator.hasReferencedIterator());
         auto parentIterator = childIterator.getReferencedIteratorTranslator();
         if (stage == ConsumeStage::AfterLoop) // the loop below, in the pipeline that ends in this join's hashtable
            notePipelineIterator(childIterator.iterator, leftPipelineBreakerOperator, false, feedsSink(leftPipelineBreakerOperator));

         assert(ftiBefore.getIterators().size() == 2);
         switch (stage) {
            case ConsumeStage::Prepare:
               break;
            case ConsumeStage::TLSPrepare:
               if (tlsSettingSet) {
                  out << fw::fmt("auto& {} = {}.local();", tlsLocalAfter, ftiAfter.name()) << fw::endl()
                      << fw::fmt("auto& {} = {}.local();", tlsLocalBefore, ftiBefore.name()) << fw::endl();
               }
               if (tlsHashtable.get())
                  out << hashtable.localEntries(tlsLocalHT) << fw::endl();
               break;
            case ConsumeStage::BeforeLoop:
               out << ftiBefore.appendEmptyTree(handleStorage[join], tlsLocalBefore, false) << fw::endl()
                   << "bool inserted_something = false;" << fw::endl()
                   << ftiBefore.genInsertHandleStorage() << fw::endl();
               break;
            case ConsumeStage::InLoop:
               out << ftiBefore.insertAsChild(handleStorage[join], true, true) << fw::endl()
                   << "inserted_something = true;" << fw::endl();
               break;
            case ConsumeStage::AfterLoop:
               out << ftiAfter.genHandleStorage() << fw::endl()
                   << "if (inserted_something) {" << fw::endl()
                   << fw::fmt("auto {} = {}::fromHandleStorage({});", parentIterator.name(), parentIterator.getClassname(), ftiBefore.handleStorage()) << fw::endl()
                   << fw::fmt("for (auto {0} = {1}; !{2}; ++{0}) {{", childIterator.name(), childIterator.fromReferencedIterator(parentIterator), childIterator.isLast()) << fw::endl()
                   << childIterator.dereferenceIUs() << fw::endl()
                   << ftiAfter.appendEmptyTree(handleStorage[join], tlsLocalAfter) << fw::endl()
                   << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                   << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), fw::fmt("std::move({})", handleStorage[join].gen()), tlsLocalHT) << fw::endl()
                   << "  }" << fw::endl() // for loop
                   << "}" << fw::endl(); // if
               break;
         }
      } else { // BI or other sources
         assert(ftiBefore.getIterators().size() == 1);

         switch (stage) {
            case ConsumeStage::Prepare:
               break;
            case ConsumeStage::TLSPrepare:
               if (tlsSettingSet)
                  out << fw::fmt("auto& {} = {}.local();", tlsLocalAfter, ftiAfter.name()) << fw::endl();
               if (tlsHashtable.get())
                  out << hashtable.localEntries(tlsLocalHT) << fw::endl();
               out << ftiAfter.genHandleStorage() << fw::sendl();
               break;
            case ConsumeStage::BeforeLoop:
               out << "// nothing to do before loop" << fw::endl();
               break;
            case ConsumeStage::InLoop:
               out << ftiAfter.appendEmptyTree(handleStorage[join], tlsLocalAfter) << fw::endl()
                   << fw::fmt("auto tuple{} = {};", join.getOperatorId(), HTT::genTuple(HTT::getLeftKeys(join))) << fw::endl()
                   << hashtable.hash(hash, fw::lc("tuple", join.getOperatorId())) << fw::endl()
                   << hashtable.insert(hash, fw::lc("tuple", join.getOperatorId()), fw::fmt("std::move({})", handleStorage[join].gen()), tlsLocalHT) << fw::endl();
               break;
            case ConsumeStage::AfterLoop:
               out << "// nothing todo after loop" << fw::endl();
               break;
         }
      }
   } else { // probe phase, lookups in the HT.
      FWContainer treeIterator = fw::lc("treeIter", join.getOperatorId());
      FWContainer htIter = fw::lc("htIter", join.getOperatorId());
      switch (stage) {
         case ConsumeStage::Prepare:
            out << "// nothing todo in prepare phase: AlgebraVisitor::Prepare" << fw::endl();
            break;
         case ConsumeStage::TLSPrepare:
            out << "// nothing to TLS prepare" << fw::endl();
            break;
         case ConsumeStage::BeforeLoop:
            out << "// nothing todo in probe phase: AlgebraVisitor::BeforeLoop" << fw::endl();
            break;
         case ConsumeStage::InLoop: {
            // With shared lists (finalizeGrouped), a key's chain holds one entry, whose element refers to the list all
            // elements with the key share, so the walk below appends once. The grouping binds the elements through the
            // handles the hashtable stores.
            if (sharesBottomInsertLists(join) && !childIterator.hasIteratedIUs())
               throw std::logic_error("shareBottomInsertLists: bottom insert " + std::to_string(join.getOperatorId()) + " stores no element handle in its hashtable");
            // FACTDB_COUNT_BI_*: the append-factor counters of an instrumented build (QueryCounters.hpp), empty otherwise.
            out << hashtable.hash(hash, HTT::getRightKeys(join)) << fw::endl()
                << hashtable.lookup(hash, htIter) << fw::endl()
                << fw::fmt("FACTDB_COUNT_BI_PROBE({}, !!{});", join.getOperatorId(), htIter) << fw::endl()
                << fw::fmt("while (!!{}) {{ // chain traversal start", htIter) << fw::endl()
                << fw::fmt("  FACTDB_COUNT_BI_APPEND({});", join.getOperatorId()) << fw::endl()
                << fw::fmt("  {{") << fw::endl();
            if (!childIterator.hasIteratedIUs()) {
               auto hashtableIterator = childIterator.getReferencedIteratorTranslator();
               out << fw::fmt("auto {} = {};", treeIterator, childIterator.fromReferencedIterator(hashtableIterator)) << fw::endl();
            } else {
               out << fw::fmt("auto& {} = {}->val;", treeIterator, htIter) << fw::endl();
            }
            FHandle h("treeIter", join.getOperatorId());
            out << ftiAfter.insertAsChild(h, false) << fw::endl()
                << "  }" << fw::endl();
            switch (join.getJoinType()) {
               case JoinType::RightSemi:
                  out << "break;" << fw::endl();
                  break;
               case JoinType::Inner:
                  out << hashtable.lookupNext(htIter) << fw::sendl();
                  break;
            }

            out << "} // chain traversal stop" << fw::endl();
         } break;
         case ConsumeStage::AfterLoop:
            out << "// nothing todo in probe phase: AlgebraVisitor::AfterLoop" << fw::endl();
            break;
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// ... and consume for top-inserts
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitConsumeTopInsert(const ConsumeStage stage, const InnerJoin& join, const Operator* caller) {
   // get initial operator of pipeline
   const Operator& leftPipelineBreakerOperator = FindPipelineBreaker::getPipelineStarter(*join.getLeftChild());
   auto ftiBefore = getFTreeTranslator(join, tree_deriver_, Before);
   auto hashtable = getHashTableTranslator(join, tree_deriver_);
   auto hash = fw::fmt("hash{}", join.getOperatorId());
   auto tlsSettingFactorizedSet = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();

   const InnerJoin* leftJoin = InnerJoin::dynCast(&leftPipelineBreakerOperator);
   if (caller == join.getLeftChild().get()) { // build phase, build the HT
      auto htIterator = ftiBefore.getFrontIteratorTranslator();
      auto tlsLocalHT = tlsHashtable.get() ? fw::fmt("localHT{}", join.getOperatorId()) : fw::nop();
      if (leftJoin != nullptr && leftJoin->getJoinMode() == JoinMode::BottomInsert) {
         // values are already inserted into tree & materialized
         switch (stage) {
            case ConsumeStage::Prepare:
               out << "// nothing to do prepare loop" << fw::endl();
               break;
            case ConsumeStage::TLSPrepare:
               if (tlsHashtable.get())
                  out << hashtable.localEntries(tlsLocalHT) << fw::endl();
               else
                  out << "// nothing to TLS prepare" << fw::endl();
               break;
            case ConsumeStage::BeforeLoop:
               out << "// nothing to do before loop" << fw::endl();
               break;
            case ConsumeStage::InLoop:
               out << "// nothing to do in loop" << fw::endl();
               break;
            case ConsumeStage::AfterLoop: {
               auto keyType = storedValue(join, tree_deriver_, FWContainer("iterCopy"));
               out << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                   << fw::fmt("auto iterCopy = {};", htIterator.name()) << fw::endl()
                   << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), std::move(keyType), tlsLocalHT) << fw::endl();
            } break;
         }
      } else if (leftPipelineBreakerOperator.getType() == Operator::TableScan) { // same as in case of normal join
         // table scan on the left side
         if (stage == ConsumeStage::TLSPrepare && tlsHashtable.get()) {
            out << hashtable.localEntries(tlsLocalHT) << fw::endl();
         } else if (stage == ConsumeStage::AfterLoop) {
            auto values = storedValue(join, tree_deriver_, htIterator.name());
            out << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), std::move(values), tlsLocalHT) << fw::endl();
         }
      } else {
         auto tlsLocal = tlsSettingFactorizedSet ? fw::fmt("localFTI{}before", join.getOperatorId()) : fw::nop();
         // we have to take care that the values from the left are correctly materialized since they are currently not materialized.
         switch (stage) {
            case ConsumeStage::Prepare: break;
            case ConsumeStage::TLSPrepare:
               if (tlsSettingFactorizedSet)
                  out << fw::fmt("auto& {} = {}.local();", tlsLocal, ftiBefore.name()) << fw::endl();
               if (tlsHashtable.get())
                  out << hashtable.localEntries(tlsLocalHT) << fw::endl();
               if (useAppendCache())
                  out << ftiBefore.genHandleStorage() << fw::endl();
               break;
            case ConsumeStage::BeforeLoop:
               out << ftiBefore.appendEmptyTree(handleStorage[join], tlsLocal, useAppendCache()) << fw::endl()
                   << "bool inserted_something = false;" << fw::endl()
                   << ftiBefore.genInsertHandleStorage() << fw::endl();
               break;
            case ConsumeStage::InLoop:
               // A node not appended in this call (`fresh` false) has the same join key, whose matches were inserted when it
               // was appended. Appends that keep HTV/LAZY's per-level cache leave `fresh` true.
               if (useAppendCache())
                  out << fw::fmt("if ({}.fresh)", ftiBefore.handleStorage()) << fw::endl();
               out << ftiBefore.insertAsChild(handleStorage[join], true, true) << fw::endl();
               if (!useAppendCache())
                  out << "inserted_something = true;" << fw::endl();
               break;
            case ConsumeStage::AfterLoop: {
               if (!useAppendCache()) {
                  auto childIterator = ftiBefore.getMergingIteratorTranslator();
                  auto parentIterator = childIterator.getReferencedIteratorTranslator();
                  if (!childIterator.hasIteratedIUs()) {
                     out << "if (inserted_something) {" << fw::endl()
                         << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                         << fw::fmt("{} iterInst(std::move({}), {});", parentIterator.getQualifiedIteratorName(), handleStorage[join].gen(), ftiBefore.name()) << fw::endl()
                         << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), "std::move(iterInst)", tlsLocalHT) << fw::endl()
                         << "}" << fw::endl();
                  } else if (childIterator.getIteratedIUs() == parentIterator.getIteratedIUs()) {
                     auto insertedIterator = childIterator.fromReferencedIterator(parentIterator);
                     if (hashtableHasSizeSlot(join, tree_deriver_))
                        insertedIterator = fw::lc("std::make_tuple(0, ", std::move(insertedIterator), ")");

                     out << "if (inserted_something) {" << fw::endl()
                         << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                         << fw::fmt("auto {} = {}::fromHandleStorage({});", parentIterator.name(), parentIterator.getClassname(), ftiBefore.handleStorage()) << fw::endl()
                         << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), std::move(insertedIterator), tlsLocalHT) << fw::endl()
                         << "}" << fw::endl();
                  } else {
                     out << "if (inserted_something) {" << fw::endl()
                         << fw::fmt("auto {} = {}::fromHandleStorage({});", parentIterator.name(), parentIterator.getClassname(), ftiBefore.handleStorage()) << fw::endl()
                         << fw::fmt("for (auto childIterator = {}; !childIterator.isLast(); ++childIterator) {{", childIterator.fromReferencedIterator(parentIterator)) << fw::endl()
                         << fw::fmt("  auto [{}] = *childIterator;", fw::iter(childIterator.getIteratedIUs())) << fw::endl()
                         << hashtable.hash(hash, HTT::getLeftKeys(join)) << fw::endl()
                         << fw::fmt("  auto childIteratorCopy = {};", hashtableHasSizeSlot(join, tree_deriver_) ? "std::make_tuple(0, childIterator)" : "childIterator") << fw::endl()
                         << hashtable.insert(hash, HTT::genTuple(HTT::getLeftKeys(join)), "std::move(childIteratorCopy)", tlsLocalHT) << fw::endl()
                         << fw::fmt("  }}") << fw::endl() // for loop
                         << fw::fmt("}}") << fw::endl(); // if
                  }
               }
            } break;
         }
      }
   } else { // probe phase
      FWContainer htIter = fw::lc("htIter", join.getOperatorId());
      switch (stage) {
         case ConsumeStage::Prepare:
            out << "// forward prepare" << fw::endl();
            join.consumerConsume(ConsumeStage::Prepare, *this);
            break;
         case ConsumeStage::TLSPrepare:
            join.consumerConsume(ConsumeStage::TLSPrepare, *this);
            break;
         case ConsumeStage::BeforeLoop:
            out << "// nothing todo in probe phase: AlgebraVisitor::BeforeLoop" << fw::endl();
            break;
         case ConsumeStage::InLoop: {
            auto afterTree = getFTreeTranslator(join, tree_deriver_, After);
            out << fw::context_switch() << fw::endl()
                << hashtable.hash(hash, HTT::getRightKeys(join)) << fw::endl()
                << hashtable.lookup(hash, htIter) << fw::endl()
                << fw::fmt("if (!{}) continue;", htIter) << fw::endl();
            join.consumerConsume(ConsumeStage::BeforeLoop, *this);
            out << fw::context_switch() << fw::endl();

            if (useHTV.get() != HTVMode::NONE && afterTree.isComposedTree()) {
               auto mergingIterator = afterTree.getFTree().getMergingIterator() ? afterTree.getMergingIteratorTranslator() : afterTree.getIteratorTranslator(afterTree.getIterators().back());

               const Operator& starter = FindPipelineBreaker::getPipelineStarter(*join.getRightChild());
               notePipelineIterator(mergingIterator.iterator, starter, false, feedsSink(starter));
               out << afterTree.constructHashtableView(hashtable, htIter, mergingIterator) << fw::endl()
                   << fw::fmt("for (;!{0}.isLast(); ++{0}) {{", mergingIterator.name()) << fw::endl()
                   << mergingIterator.dereferenceIUs() << fw::endl_non_empty()
                   << fw::context_switch() << fw::endl();
               join.consumerConsume(ConsumeStage::InLoop, *this);
               out << fw::context_switch() << fw::endl()
                   << "}" << fw::endl()
                   << fw::context_switch() << fw::endl();
            } else if (useHTV.get() == HTVMode::LAZY && afterTree.hasInsertIndexNode()) {
               out << fw::fmt("auto {} = std::tie({},{});", afterTree.getLowerIteratorTranslator().name(), hashtable.name(), htIter) << fw::endl();
               join.consumerConsume(ConsumeStage::InLoop, *this);
            } else {
               switch (join.getJoinType()) {
                  case JoinType::RightSemi:
                     out << fw::fmt("for (;!!{0};{0}=nullptr) {{ // chain traversal start", htIter) << fw::endl();
                     break;
                  case JoinType::Inner:
                     out << fw::fmt("for (;!!{};{}) {{ // chain traversal start", htIter, hashtable.lookupNext(htIter)) << fw::endl();
                     break;
               }

               // in the topmost pipe, an additional iterator is added for the iteration through all elemments.
               // therefore, we have to check here, if this iterator exists. This is always the last iterator and this must have a reference iterator (to the merging iterator).
               auto childIterator = ftiBefore.getIterators().back().hasReferencedIterator() ? ftiBefore.getIteratorTranslator(ftiBefore.getIterators().back()) : ftiBefore.getMergingIteratorTranslator();

               if (!childIterator.hasIteratedIUs()) {
                  assert(childIterator.hasReferencedIterator());
                  auto htIterator = childIterator.getReferencedIteratorTranslator();

                  out << "{" << fw::endl()
                      << fw::fmt("[[maybe_unused]] auto& {} = {}->val;", childIterator.name(), htIter) << fw::endl()
                      << fw::fmt("// auto {} = {};", childIterator.name(), childIterator.fromReferencedIterator(htIterator)) << fw::endl();
               } else if (ftiBefore.tree_.getTableScan() != nullptr) {
                  auto htIterator = ftiBefore.getMergingIteratorTranslator();
                  out << "{" << fw::endl()
                      << fw::fmt("[[maybe_unused]] auto& {} = {}->val;", htIterator.name(), htIter) << fw::endl();
                  if (htIterator.iterator.getIteratorID() != childIterator.iterator.getIteratorID()) {
                     out << fw::fmt("[[maybe_unused]] auto {} = {};", childIterator.name(), childIterator.fromReferencedIterator(htIterator.name())) << fw::endl()
                         << childIterator.dereferenceIUs() << fw::endl();
                  }
               } else if (&childIterator.iterator == ftiBefore.tree_.getMergingIterator()) {
                  out << "{" << fw::endl()
                      << fw::fmt("[[maybe_unused]] auto {} = {}->val;", childIterator.name(), htIter) << fw::endl()
                      << fw::condition(hashtableHasSizeSlot(join, tree_deriver_), fw::fmt("[[maybe_unused]] const auto& [{}] = *std::get<1>({});", fw::iter(childIterator.getIteratedIUs()), childIterator.name()), childIterator.dereferenceIUs()) << fw::endl();
               } else {
                  assert(childIterator.hasReferencedIterator());
                  auto htIterator = childIterator.getReferencedIteratorTranslator();

                  out << fw::fmt("auto& {} = {}->val;", htIterator.name(), htIter) << fw::endl()
                      << fw::fmt("for (auto {0} = {1}; !{0}.isLast(); ++{0}) {{", childIterator.name(), childIterator.fromReferencedIterator(htIterator)) << fw::endl()
                      << fw::pushSeparator(", ")
                      << childIterator.dereferenceIUs() << fw::endl()
                      << fw::endl();
               }
               assert(ftiBefore.getFTree().getInsertedTree() != nullptr);
               if (/*useHTV.get() == HTVMode::NONE &&*/ afterTree.isComposedTree()) {
                  auto mergingIterator = afterTree.getFTree().getMergingIterator() ? afterTree.getMergingIteratorTranslator() : afterTree.getIteratorTranslator(afterTree.getIterators().back());
                  if (afterTree.hasComposedSubiterator()) {
                     out << afterTree.constructMergingIterator(mergingIterator) << fw::endl()
                         << fw::fmt("for (; !{}; ++{}) {{", mergingIterator.isLast(), mergingIterator.name()) << fw::endl()
                         << mergingIterator.dereferenceIUs() << fw::endl();
                  } else {
                     out << "{" << fw::endl()
                         << afterTree.constructMergingIterator(mergingIterator) << fw::endl()
                         << mergingIterator.dereferenceIUs() << fw::endl();
                  }
               }

               out << fw::context_switch() << fw::endl();
               join.consumerConsume(ConsumeStage::InLoop, *this);
               if (/* useHTV.get() == HTVMode::NONE && */ afterTree.isComposedTree())
                  out << "}" << fw::endl();
               out << fw::context_switch() << fw::endl()
                   << "  }" << fw::endl()
                   << "} // chain traversal stop" << fw::endl()
                   << fw::context_switch() << fw::endl();
            }
            join.consumerConsume(ConsumeStage::AfterLoop, *this);
            out << fw::context_switch() << fw::endl();
         } break;
         case ConsumeStage::AfterLoop:
            out << "// nothing todo in probe phase: AlgebraVisitor::AfterLoop" << fw::endl();
            break;
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// dispatch consume in joins: call the respective function for top- or botom-inserts
// ---------------------------------------------------------------------------------------------------
void CodegenFactorized::visitConsume(const ConsumeStage stage, const InnerJoin& join, const Operator* caller) {
   switch (join.getJoinMode()) {
      case JoinMode::BottomInsert:
         return visitConsumeBottomInsert(stage, join, caller);
      case JoinMode::TopInsert:
         return visitConsumeTopInsert(stage, join, caller);
   }
}
// ---------------------------------------------------------------------------------------------------
bool CodegenFactorized::emitSinkMultiplicity(const Print& print, const Operator& caller) {
   // Where the sink reads every column, every node is positioned and each position is one tuple.
   if (print.getRequiredIus().size() == print.getChild()->collectIUs().size()) return false;
   const auto& pipelineBreaker = FindPipelineBreaker::getPipelineStarter(caller);
   if (pipelineBreaker.getType() != Operator::InnerJoin) return false;
   // As the count below: the after-tree's iterator counts the tuples below its current position.
   const auto& join = static_cast<const InnerJoin&>(pipelineBreaker);
   const auto& afterTree = getFTreeTranslator(join, tree_deriver_, After);
   FIteratorTranslator iterator(afterTree.getIterators().back());
   out << fw::fmt("const size_t multiplicity{} = {};", print.getOperatorId(), iterator.iteratedTupleSize(join.getJoinMode() == JoinMode::TopInsert)) << fw::endl();
   return true;
}
// ---------------------------------------------------------------------------------------------------
// generate factorized count.
void CodegenFactorized::visitConsume(const ConsumeStage stage, const Count& count, const Operator* caller) {
   assert(caller == count.getChild().get());
   switch (stage) {
      case ConsumeStage::Prepare: {
         const auto& pipelineBreaker = FindPipelineBreaker::getPipelineStarter(*caller);
         if (pipelineBreaker.getType() == Operator::InnerJoin) {
            auto& childJoin = *InnerJoin::dynCast(&pipelineBreaker);
            const auto& leftInputOfJoin = FindPipelineBreaker::getPipelineStarter(*childJoin.getLeftChild());
            std::optional<size_t> clearedHere;
            if (leftInputOfJoin.getType() == Operator::InnerJoin && InnerJoin::dynCast(&leftInputOfJoin)->getJoinMode() == JoinMode::BottomInsert) {
               auto leftIterator = getFTreeTranslator(childJoin, tree_deriver_, Before).getMergingIteratorTranslator();
               out << fw::fmt("{}::clearCachedIteratedTupleSize(fti{}after);", leftIterator.getQualifiedIteratorName(), leftInputOfJoin.getOperatorId()) << fw::endl();
               clearedHere = leftInputOfJoin.getOperatorId();
            }
            // IR-based generator: the count reads build-side trees with their count cache on, at any depth below the
            // counted tree. So the position counts iterableSize left in the size slots are cleared here, after the last
            // pipeline that positions in those trees. The tree this count's own loop scans is skipped: the loop still
            // reads them (isSubtreeEmpty) and the cache never reaches its positioned nodes. It is the after-tree of the
            // first BottomInsert join down the probe sides of TopInsert joins.
            if (useIRGenerator.get()) {
               const Operator* scanned = &childJoin;
               while (scanned->getType() == Operator::InnerJoin && InnerJoin::dynCast(scanned)->getJoinMode() == JoinMode::TopInsert)
                  scanned = &FindPipelineBreaker::getPipelineStarter(*InnerJoin::dynCast(scanned)->getRightChild());
               for (const auto& [joinId, clear] : iterableSizedTrees)
                  if (joinId != scanned->getOperatorId() && joinId != clearedHere)
                     out << clear << fw::endl();
            }
         } else {
            out << "// nothing to prepare in consume of count" << fw::endl();
         }
      } break;
      case ConsumeStage::TLSPrepare: {
         bool parallel = SettingBase::getSetting<bool>("codegen.parallelFor")->get();
         bool parallelForTLS = parallel && SettingBase::getSetting<bool>("codegen.parallelFor.tls")->get();

         if (parallelForTLS)
            out << fw::fmt("auto& counter{0}_ref = tls_counter{0}.local();", count.getOperatorId()) << fw::endl();
         else if (parallel)
            out << fw::fmt("std::atomic_ref counter{0}_ref(counter{0});", count.getOperatorId()) << fw::endl();
         else
            out << fw::fmt("auto& counter{0}_ref = counter{0};", count.getOperatorId()) << fw::endl();
      } break;
      case ConsumeStage::BeforeLoop:
         break;
      case ConsumeStage::InLoop: {
         auto counterVar = fw::fmt("counter{0}_ref", count.getOperatorId());
         const auto& pipelineBreaker = FindPipelineBreaker::getPipelineStarter(*caller);
         switch (pipelineBreaker.getType()) {
            case Operator::TableScan:
               out << counterVar << "++" << fw::sendl();
               break;
            case Operator::InnerJoin: {
               const InnerJoin& leftJoin = static_cast<const InnerJoin&>(pipelineBreaker);
               const auto& afterTree = getFTreeTranslator(leftJoin, tree_deriver_, After);
               FIteratorTranslator iterator(afterTree.getIterators().back());
               out << fw::fmt("{} += {};", counterVar, iterator.iteratedTupleSize(static_cast<const InnerJoin&>(pipelineBreaker).getJoinMode() == JoinMode::TopInsert)) << fw::endl();
               break;
            }
            case Operator::Count:
            case Operator::Print:
            case Operator::Selection:
            case Operator::Reference:
               unreachable();
            case Operator::CrossProduct:
               not_implemented();
         }
      } break;
      case ConsumeStage::AfterLoop:
         break;
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
