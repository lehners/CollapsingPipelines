#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/ranges.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewConstructor : public FIteratorGenerator {
   std::unordered_set<size_t> fixedNodes;
   std::unordered_set<size_t> variableNodes;

   ViewConstructor(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {}

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void ViewConstructor::visitRoot(const FNodeMerged& node) {
   fixedNodes = iterator.getOwner().collectComposedAvailableNodes();
   for (auto& nodeId : iterator.getRequiredNodeIDs()) {
      if (!fixedNodes.contains(nodeId)) {
         variableNodes.insert(nodeId);
      }
   }

   out << fw::fmt("{}(const {}& upper_, const {}& lower_)", FTreeUtil::getIteratorName(iterator), FTreeUtil::getQualifiedIteratorName(*iterator.getOwner().getTopIterator()), FTreeUtil::getQualifiedIteratorName(*iterator.getOwner().getLowerIterator())) << fw::endl()
       << fw::fmt(" : upper(upper_), lower(lower_)");
   if (!variableNodes.empty()) {
      visit(node.getOwningNode());
   }
   out << " {}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void ViewConstructor::visit(const FNodeOwning& node) {
   // generate stack of necessary nodes for increment in inverse order
   for (auto& child : node.getChildren()) {
      if (!isNodeRequired(*child))
         continue;
      if (variableNodes.contains(child->getNodeId())) { // we have to create an entry
         FTreeUtil childUtil(*child);
         auto isFromTop = iterator.getOwner().getTopTree()->containsIU(*child->getIUs().front());
         auto* tree = isFromTop ? iterator.getOwner().getTopTree() : iterator.getOwner().getLowerTree();
         auto treeTranslator = FTreeTranslator(*tree, isFromTop ? "upper" : "lower");

         if (fixedNodes.contains(node.getNodeId())) { // first node, switch from reference iterator to this iterator
            out << fw::fmt(", {}({}.begin{}())", childUtil.iteratorVar(), treeTranslator.name(), child->getNodeId(), FTreeUtil(node).iteratorVar());
         } else {
            out << fw::fmt(", {}({}.begin{}({}))", childUtil.iteratorVar(), treeTranslator.name(), child->getNodeId(), FTreeUtil(node).iteratorVar());
         }
      }
      apply(*child);
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
