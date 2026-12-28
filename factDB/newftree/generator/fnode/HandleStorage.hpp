#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/iterator/IteratorVars.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HandleStorage : public FNodeGenerator {
   FTreeTranslator mergedFTreeTranslator;
   const FIterator& iterator;
   bool doIterators = true;

   HandleStorage(FileWriter& o, const FTree& mergedFTree)
      : FNodeGenerator(o), mergedFTreeTranslator(mergedFTree, "container"), iterator(*mergedFTree.getTopIterator()){};

   void visit(const FNodeOwning&) override { unreachable(); }
   void visit(const FNodeMerged& node) override { impl(node); }
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeIndex& node) override;
   void visitRoot(const FNodeMerged& node) override;

   void impl(const FNode& node);
};
// ---------------------------------------------------------------------------------------------------
inline void HandleStorage::visitRoot(const FNodeMerged& afterInsertTreeNode) {
   out << "struct HandleStorage {" << fw::endl();
   assert(mergedFTreeTranslator.getFTree().wasMerged());
   auto& upperTree = *mergedFTreeTranslator.getFTree().getTopTree();

   doIterators = true;
   if (upperTree.isComposedTree()) {
      visit(upperTree.getRootNode());
   } else {
      IteratorVars iterVars(out, iterator, FTreeTranslator(upperTree).classname());
      iterVars.apply(upperTree.getRootNode());
      // todo fix case where references occur => required if in generated tree required
      out << fw::endl();
   }

   doIterators = false;
   visit(afterInsertTreeNode);
   out << "};" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void HandleStorage::impl(const FNode& node) {
   if (doIterators) {
      if (node.getComposed() != nullptr)
         return;
      // auto collectedNodes = afterInsertFNode.getCollectedNodes();
      out << fw::fmt("{}::{} {} = {{}};", FTreeTranslator(*mergedFTreeTranslator.getFTree().getTopTree()).classname(), FTreeUtil(node).iteratorType(), FTreeUtil(node).iteratorVar()) << fw::endl();
      recurseChildren(node);
   } else {
      if (mergedFTreeTranslator.getFTree().getLowerTree()->containsIU(*node.getIUs().front()))
         return;
      out << fw::fmt("{}::{}::Iterator handle{};", mergedFTreeTranslator.classname(), FTreeUtil(node).listType(), node.getNodeId()) << fw::endl();
      recurseChildren(node);
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HandleStorage::visit(const FNodeReferencing& node) {
   if (doIterators) { // here for legacy reasons, I was to lazy to check if this is really required
      impl(node);
   } // else iterator cache is not required.
}
// ---------------------------------------------------------------------------------------------------
inline void HandleStorage::visit(const FNodeIndex& node) {
   if (doIterators) {
      impl(node);
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------