#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewListReferences : public FNodeGenerator {
   std::unordered_set<size_t> availableNodes;
   const FTree& fTree;
   bool isReferencedSubtree = false;
   bool composedSubtree = false;

   explicit ViewListReferences(FileWriter& o, const FTree& mergedFTree) : FNodeGenerator(o), availableNodes(mergedFTree.collectComposedAvailableNodes()), fTree(mergedFTree) {}

   void visit(const FNodeMerged& node) override;
   void visitRoot(const FNodeMerged& node) override;
   void visit(const FNodeOwning&) override { unreachable(); }
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeIndex& node) override;

   private:
   void genTypeString(const FNode& node);
   FTreeTranslator genTreeTranslator(const FNode& referencedNode);
};
// ---------------------------------------------------------------------------------------------------
inline FTreeTranslator ViewListReferences::genTreeTranslator(const FNode& referencedNode) {
   if (fTree.getTopTree()->containsNode(referencedNode)) {
      return FTreeTranslator(*fTree.getTopTree(), "upper");
   } else {
      return FTreeTranslator(*fTree.getLowerTree(), "lower");
   }
}
// ---------------------------------------------------------------------------------------------------
inline void ViewListReferences::genTypeString(const FNode& node) {
   assert(!node.getIUs().empty());

   auto collectedNodes = node.getCollectedNodes();
   assert(!collectedNodes.empty());
   auto treeTranslator = genTreeTranslator(isReferencedSubtree ? node : *collectedNodes.front());

   if (!composedSubtree && availableNodes.contains(node.getNodeId()) && !isReferencedSubtree) {
      auto listIterator = fw::iter(collectedNodes | std::views::transform([&](const FNode* cur) { return fw::fmt("{}::{}::Iterator", treeTranslator.classname(), FTreeUtil(*cur).listType()); }));
      if (collectedNodes.size() == 1)
         out << fw::fmt("using {} = IteratorWrapper<{}>;", FTreeUtil(node).listType(), listIterator) << fw::endl();
      else
         out << fw::fmt("using {} = IteratorWrapper<std::tuple<{}>>;", FTreeUtil(node).listType(), listIterator) << fw::endl();
   } else if (!composedSubtree && node.getComposed() == nullptr) {
      // Same node selection as the branch below: inside a reference subtree the ids carry over verbatim, so
      // the referenced tree names the node by its own id. collectedNodes.front() is the id one merge step
      // further back, which the tree named by treeTranslator does not declare.
      out << fw::fmt("using {0} = {1}::{2};", FTreeUtil(node).listType(), treeTranslator.classname(), FTreeUtil(isReferencedSubtree ? node : *collectedNodes.front()).listType()) << fw::endl();
   } else if (collectedNodes.size() == 1) {
      auto& referencedNode = isReferencedSubtree ? node : *collectedNodes.front();
      out << fw::fmt("using {} = IteratorWrapper<{}::{}::Iterator>;", FTreeUtil(node).listType(), treeTranslator.classname(), FTreeUtil(referencedNode).listType()) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void ViewListReferences::visitRoot(const FNodeMerged& node) {
   genTypeString(node);
   TemporarySetter tcs(composedSubtree, composedSubtree || node.getComposed() != nullptr);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewListReferences::visit(const FNodeMerged& node) {
   genTypeString(node);
   auto collectedNodes = node.getCollectedNodes();
   TemporarySetter tcs(composedSubtree, composedSubtree || node.getComposed() != nullptr || collectedNodes.front()->type == FNode::Index);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewListReferences::visit(const FNodeReferencing& node) {
   genTypeString(node);
   TemporarySetter ts(isReferencedSubtree, true);
   TemporarySetter tcs(composedSubtree, composedSubtree || node.getComposed() != nullptr);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewListReferences::visit(const FNodeIndex& node) {
   genTypeString(node);
   TemporarySetter ts(isReferencedSubtree, true);
   TemporarySetter tcs(composedSubtree, true);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
