#ifndef H_FACTDB_FACT_DB_ALGEBRA_VISITORS_CODEGENEXPANDED_HPP
#define H_FACTDB_FACT_DB_ALGEBRA_VISITORS_CODEGENEXPANDED_HPP
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/visitors/AlgebraVisitor.hpp"
#include "factDB/queryc/writer/FileWriter.hpp"
#include <string_view>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
class CodegenExpanded : public AlgebraVisitorDB {
   protected:
   FileWriter& out;
   std::vector<uint32_t> requiredTableIds;
   std::vector<std::string> mismatchDebugOutput = {};
   /// codegen.reportTreeSizes: one statement per real tree, printed after the result count
   std::vector<std::string> treeSizeOutput = {};

   virtual void addHeaders();
   virtual std::string execMode() { return "CodegenFlat"; }

   /// A sink's accumulator `<name><id>` (a counter, the output sink's checksum): per thread where the loop runs in
   /// parallel with thread-local state, atomic where it runs in parallel without, plain serially. `bind` makes
   /// `<name><id>_ref` the one the loop adds into, `merge` sums the thread-local ones after the loop.
   void declareAccumulator(std::string_view type, std::string_view name, size_t operatorId);
   void bindAccumulator(std::string_view name, size_t operatorId);
   void mergeAccumulator(std::string_view name, size_t operatorId);
   /// codegen.reportTreeSizes: print treeSizeOutput and `treesize-result <counter<id>>` after the result.
   void reportTreeSizes(size_t operatorId);
   /// Under `-v`: throw if `counter<id>` is not the query's expected result size.
   void validateResultSize(size_t operatorId);
   /// Closes the scope `genFunctionHeader` opens for the list statistics (`infra::list::doCounts`).
   void closeCountStats();
   /// Emits `const size_t multiplicity<id>`, the flat tuples one output-sink position stands for, and returns true;
   /// false where every position is one tuple. A factorized pipeline does not walk the nodes the sink does not read,
   /// so there it is their tuple count.
   virtual bool emitSinkMultiplicity(const Print&, const Operator&) { return false; }

   public:
   explicit CodegenExpanded(const Database& db, FileWriter& writer);
   /// Destructor
   ~CodegenExpanded() override = default;

   void visitPrepare(const Stage, const TableScan& op) override;

   void visitProduce(const InnerJoin& join) override;
   void visitProduce(const Print& print) override;
   void visitProduce(const Selection& selection) override;
   void visitProduce(const TableScan& tableScan) override;
   void visitProduce(const Count& count) override;
   void visitProduce(const CrossProduct& count) override;

   void visitConsume(const AlgebraVisitor::ConsumeStage stage, const InnerJoin& join, const Operator* caller) override;
   void visitConsume(const AlgebraVisitor::ConsumeStage stage, const Print& print, const Operator* caller) override;
   void visitConsume(const AlgebraVisitor::ConsumeStage stage, const Selection& selection, const Operator* caller) override;
   void visitConsume(const AlgebraVisitor::ConsumeStage stage, const Count&, const Operator*) override;
   void visitConsume(const AlgebraVisitor::ConsumeStage stage, const CrossProduct&, const Operator*) override;

   void open() override;
   void close() override;

   void produceGeneratorInfo(const Operator& op);

   static FWContainer recorderTime();
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
#endif // H_FACTDB_FACT_DB_ALGEBRA_VISITORS_CODEGENEXPANDED_HPP
