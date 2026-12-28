#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewGetIteratorRef : public FIteratorGenerator {
   std::unordered_set<size_t> availableNodes;

   ViewGetIteratorRef(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {
      availableNodes = iterator.getOwner().collectComposedAvailableNodes();
   }
   void visit(const FNodeOwning& node) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeReferencing& node) override;
   void visitRoot(const FNodeMerged& node) override;

   void generateIterator(const FNode& node) const;
};
// ---------------------------------------------------------------------------------------------------
inline void ViewGetIteratorRef::generateIterator(const FNode& node) const {
   if (isNodeRequired(node) && !availableNodes.contains(node.getNodeId())) { // newly created iterator, just return it as is
      out << fw::fmt("auto get{0}Ref() const {{ return *{0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (!availableNodes.contains(node.getNodeId())) {
      std::cout << "some IUs not available: " << node.getIUs().front() << " in node " << node.getNodeId() << std::endl;
   } else if (node.type != FNode::Owning) {
      auto collectedNodes = node.getCollectedNodes();
      assert(!collectedNodes.empty());
      auto& firstCollectedNode = collectedNodes.front();
      bool isUpperTree = iterator.getOwner().getTopTree()->containsNode(*firstCollectedNode);
      auto treeTranslator = isUpperTree ? FTreeTranslator(*iterator.getOwner().getTopTree(), "upper") : FTreeTranslator(*iterator.getOwner().getLowerTree(), "lower");

      auto listIterator = fw::iter(collectedNodes | std::views::transform([&](const FNode* n) { return treeTranslator.getIteratorRef(n); }));
      if (collectedNodes.size() == 1) {
         out << fw::fmt("auto get{}Ref() const {{ return {}; }}", FTreeUtil(node).iteratorVar(), listIterator) << fw::endl();
      } else {
         out << fw::fmt("auto get{}Ref() const {{ return std::make_tuple({}); }}", FTreeUtil(node).iteratorVar(), listIterator) << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void ViewGetIteratorRef::visitRoot(const FNodeMerged& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewGetIteratorRef::visit(const FNodeMerged& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewGetIteratorRef::visit(const FNodeReferencing& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewGetIteratorRef::visit(const FNodeOwning& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
