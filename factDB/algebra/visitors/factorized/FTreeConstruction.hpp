#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/visitors/AlgebraVisitor.hpp"
#include "factDB/algebra/visitors/factorized/FactorizedTreeDeriver.hpp"
#include "factDB/queryc/writer/FileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
/// `-m FTreeConstruction`: prints C++ code that rebuilds a query's FTrees (FTree::printConstruction), as the starting
/// point of a regression fixture (test/factDB/newftree/TestFTreeRegression*.cpp): trim the export to the merge that
/// shows the bug, i.e. its two inputs and its result. Exported leaves carry no TableScan, which GenSingleNodeTree.cpp
/// needs, so fixtures over real leaves are hand-built.
class FTreeConstructionVisualizer : public AlgebraVisitor {
   protected:
   FileWriter out;
   FactorizedTreeDeriver deriver;

   public:
   explicit FTreeConstructionVisualizer(std::ostream& writer) : out(writer, FileWriter::Silent) {};

   void visitPrepare(const Stage s, const TableScan& op) override;
   void visitPrepare(const Stage s, const InnerJoin& op) override;
   void visitPrepare(const Stage s, const Print& op) override;
   void visitPrepare(const Stage s, const Count& op) override;

   void visitProduce(const InnerJoin& op) override;
   void visitProduce(const TableScan& op) override;
   void visitProduce(const Print& op) override;
   void visitProduce(const Selection& op) override;
   void visitProduce(const Count& op) override;
   void visitProduce(const CrossProduct&) override { __builtin_unreachable(); }

   void report(const Operator& op);
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
