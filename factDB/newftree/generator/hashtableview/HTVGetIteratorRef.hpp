#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVGetIteratorRef : public FIteratorGenerator {
   std::unordered_set<size_t> availableNodes;

   HTVGetIteratorRef(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {
      availableNodes = iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots);
   }
   void visit(const FNodeOwning& node) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeIndex& node) override;
   void visitRoot(const FNodeMerged& node) override;

   void generateIterator(const FNode& node) const;
};
// ---------------------------------------------------------------------------------------------------
inline void HTVGetIteratorRef::generateIterator(const FNode& node) const {
   if (isNodeRequired(node) && !availableNodes.contains(node.getNodeId())) { // newly created iterator, just return it as is
      out << fw::fmt("auto get{0}Ref() const {{ return *{0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (!availableNodes.contains(node.getNodeId())) {
      std::cout << "some IUs not available: " << node.getIUs().front() << " in node " << node.getNodeId() << std::endl;
   } else if (!isNodeRequired(node) && node.type != FNode::Owning) {
      out << fw::fmt("auto get{0}Ref() {{ return *get{0}(); }}", FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (node.type != FNode::Owning) {
      auto collectedNodes = node.getCollectedNodes();
      assert(!collectedNodes.empty());
      auto& firstCollectedNode = collectedNodes.front();
      bool isUpperTree = iterator.getOwner().getTopTree()->containsNode(*firstCollectedNode);
      auto lowerTreeVal = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get() ? "std::get<1>(lower->val)" : "lower->val";
      auto treeTranslator = isUpperTree ? FTreeTranslator(*iterator.getOwner().getTopTree(), "upper") : FTreeTranslator(*iterator.getOwner().getLowerTree(), lowerTreeVal);
      auto listIterator = fw::iter(collectedNodes | std::views::transform([&](const FNode* n) { return treeTranslator.getIteratorRef(n); }));
      if (collectedNodes.size() == 1) {
         out << fw::fmt("auto get{}Ref() {{ return {}; }}", FTreeUtil(node).iteratorVar(), listIterator) << fw::endl();
      } else {
         out << fw::fmt("auto get{}Ref() {{ return std::make_tuple({}); }}", FTreeUtil(node).iteratorVar(), listIterator) << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HTVGetIteratorRef::visitRoot(const FNodeMerged& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void HTVGetIteratorRef::visit(const FNodeMerged& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void HTVGetIteratorRef::visit(const FNodeReferencing& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void HTVGetIteratorRef::visit(const FNodeOwning& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
// Index nodes must not go through the FNodeGenerator default, which forwards to visit(FNodeOwning) and
// thereby hands generateIterator a node whose `type` reads Owning. The `type != FNode::Owning` guards
// below would then drop the accessor without a trace, and appendEmptyTreeHTV -- which decides what to
// emit from availableNodes alone -- still calls get<iterN>Ref() on the view.
inline void HTVGetIteratorRef::visit(const FNodeIndex& node) {
   generateIterator(node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
