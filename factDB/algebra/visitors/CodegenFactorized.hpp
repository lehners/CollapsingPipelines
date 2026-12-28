#ifndef H_FACTDB_ALGEBRA_VISITORS_CODEGEN_FACTORIZED
#define H_FACTDB_ALGEBRA_VISITORS_CODEGEN_FACTORIZED
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/visitors/CodegenExpanded.hpp"
#include "factDB/algebra/visitors/PipelineStorage.hpp"
#include "factDB/algebra/visitors/factorized/FactorizedTreeDeriver.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include <map>
#include <unordered_map>
#include <utility>
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
class CodegenFactorized : public CodegenExpanded {
   PipelineStore<FHandle> handleStorage;
   /// Every after-tree a BottomInsert ran iterableSize() on, by join id, with the statement that clears it again
   /// through the same iterator. iterableSize leaves *position* counts in the elements' size slots, the slots
   /// iteratedTupleSize's cache reads as *tuple* counts; see the count's Prepare stage.
   std::vector<std::pair<size_t, std::string>> iterableSizedTrees;
   /// The query's static facts, written as one `// query-stats:` comment at the end of the generated file (close()):
   /// joins by mode, bottom inserts with Collapsing, and the ChainList nodes of real (stored) trees (IR-based generator
   /// only, -1 otherwise).
   struct QueryStats {
      size_t topInserts = 0, bottomInserts = 0, collapsedBottomInserts = 0;
      long storedChainLists = -1, treesWithChainLists = -1;
   } queryStats;
   /// Per iterator of the query whether it requires a node below its tree's root (IRIterator::required; IR-based
   /// generator only). If no pipeline iterates with such an iterator, the stored trees and hash tables stay linear in
   /// the database size.
   std::unordered_map<const FIterator*, bool> requiresBelowRoot;
   /// The pipelines that do, keyed by the operator that starts the pipeline and whether it is a join's separate
   /// hashtable fill pass, with whether the pipeline feeds the query's sink.
   std::map<std::pair<const Operator*, bool>, bool> requiringPipelines;
   /// Records that the pipeline (starter, fillPass) iterates its tree with `iterator`, if that iterator requires a node
   /// below the root.
   void notePipelineIterator(const FIterator& iterator, const Operator& starter, bool fillPass, bool feedsSink);

   protected:
   FactorizedTreeDeriver tree_deriver_;

   void addHeaders() override;
   std::string execMode() override;

   public:
   explicit CodegenFactorized(const Database& db, FileWriter& writer) : CodegenExpanded(db, writer) {};

   void visitPrepare(const Stage s, const TableScan&) override;
   void visitPrepare(const Stage s, const InnerJoin&) override;
   void visitPrepare(const Stage, const Print&) override;
   void visitPrepare(const Stage s, const Count&) override;

   void visitProduce(const TableScan& join) override;
   void visitProduce(const InnerJoin& join) override;
   void visitConsume(const ConsumeStage stage, const InnerJoin& join, const Operator* caller) override;
   void visitConsumeBottomInsert(const ConsumeStage stage, const InnerJoin& join, const Operator* caller);
   void visitConsumeTopInsert(const ConsumeStage stage, const InnerJoin& join, const Operator* caller);
   void visitConsume(const ConsumeStage stage, const Count&, const Operator*) override;
   bool emitSinkMultiplicity(const Print& print, const Operator& caller) override;

   void open() override;
   void close() override;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
#endif // H_FACTDB_ALGEBRA_VISITORS_CODEGEN_FACTORIZED
