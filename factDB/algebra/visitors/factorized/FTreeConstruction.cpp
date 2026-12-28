#include "factDB/algebra/visitors/factorized/FTreeConstruction.hpp"
#include "factDB/algebra/Count.hpp"
#include "factDB/algebra/InnerJoin.hpp"
#include "factDB/algebra/Print.hpp"
#include "factDB/algebra/Selection.hpp"
#include "factDB/algebra/TableScan.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB::algebra::visitors;
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitPrepare(const Stage s, const TableScan& op) {
   deriver.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitPrepare(const Stage s, const InnerJoin& op) {
   deriver.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitPrepare(const Stage s, const Print& op) {
   deriver.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitPrepare(const Stage s, const Count& op) {
   deriver.visitPrepare(s, op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::report(const Operator& op) {
   auto& ftree = deriver.getFTree(op);
   ftree.printConstruction(out);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitProduce(const InnerJoin& op) {
   report(op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitProduce(const TableScan& op) {
   report(op);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitProduce(const Print& op) {
   op.getChild()->produce(*this);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitProduce(const Selection& op) {
   op.getChild()->produce(*this);
}
// ---------------------------------------------------------------------------------------------------
void FTreeConstructionVisualizer::visitProduce(const Count& op) {
   op.getChild()->produce(*this);
}
// ---------------------------------------------------------------------------------------------------
