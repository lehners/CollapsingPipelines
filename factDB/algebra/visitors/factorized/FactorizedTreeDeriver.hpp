#pragma once
#include <functional>
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/visitors/AlgebraVisitor.hpp"
#include "factDB/algebra/visitors/PipelineStorage.hpp"
#include "factDB/newftree/FTree.hpp"
#include <list>
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
class FactorizedTreeDeriver : public AlgebraVisitor {
   PipelineStore<FTree*> ftStorage;
   PipelineStore<bool> composedStorage;
   std::list<FTree> ownedTrees;
   const Operator* topmost_operator = nullptr;

   public:
   explicit FactorizedTreeDeriver() {};

   void visitPrepare(const Stage s, const TableScan&) override;
   void visitPrepare(const Stage s, const InnerJoin&) override;
   void visitPrepare(const Stage, const Print&) override;
   void visitPrepare(const Stage s, const Count&) override;

   void visitProduce(const InnerJoin&) override { __builtin_unreachable(); }
   void visitProduce(const Print&) override { __builtin_unreachable(); }
   void visitProduce(const Selection&) override { __builtin_unreachable(); }
   void visitProduce(const TableScan&) override { __builtin_unreachable(); }
   void visitProduce(const Count&) override { __builtin_unreachable(); }
   void visitProduce(const CrossProduct&) override { __builtin_unreachable(); }

   const FTree& getFTree(const Operator& op) const;
   /// Walks the operator tree and hands every derived FTree to `emit`, in the order codegen needs them.
   using TreeEmitter = std::function<void(const factDB::FTree&, fw::FileWriter&)>;
   void genRootTrees(fw::FileWriter& out, const TreeEmitter& emit);
   /// Emits with the visitor-based generator (newftree/generator).
   void genRootTrees(fw::FileWriter& out);
   /// The same walk as genRootTrees, handing each tree to `visit` without emitting or checking anything: the IR-based
   /// generator needs to see every tree of the query before it emits the first one.
   void forEachRootTree(const std::function<void(const factDB::FTree&)>& visit);
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
