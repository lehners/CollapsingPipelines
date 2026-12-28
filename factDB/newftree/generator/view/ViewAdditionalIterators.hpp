#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewAdditionalIterators : public FIteratorGenerator {
   std::unordered_set<size_t> availableNodes;
   bool isReferencedSubtree;

   ViewAdditionalIterators(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter), availableNodes(iterator.getOwner().collectComposedAvailableNodes()) {}
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeOwning& node) override;
   void visit(const FNodeReferencing& node) override;
   void visitRoot(const FNodeMerged& node) override;

   void generateIterator(const FNode& node) const;
};
// ---------------------------------------------------------------------------------------------------
inline void ViewAdditionalIterators::generateIterator(const FNode& node) const {
   if (!availableNodes.contains(node.getNodeId())) { // create newly created iterator if needed
      auto collectedNodes = node.getCollectedNodes();
      assert(isReferencedSubtree || !collectedNodes.empty());
      auto& referencedNode = isReferencedSubtree ? node : *collectedNodes.front();
      bool isUpperTree = iterator.getOwner().getTopTree()->containsNode(referencedNode);
      auto& beforeIterator = isUpperTree ? *iterator.getOwner().getTopIterator() : *iterator.getOwner().getLowerIterator();

      out << fw::fmt("{}::Iterate{} {};", FTreeUtil::getQualifiedIteratorName(beforeIterator), referencedNode.getNodeId(), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("auto get{0}() const {{ return {0}; }};", FTreeUtil(node).iteratorVar()) << fw::endl();
      // out << fw::fmt("{} {};", FTreeUtil(node).iteratorType(), FTreeUtil(node).iteratorVar()) << fw::endl()
      //     << fw::fmt("// auto get{0}() const {{ return Iterate{1}{{ {0} }}; }}", FTreeUtil(node).iteratorVar(), node.getNodeId()) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void ViewAdditionalIterators::visitRoot(const FNodeMerged& node) {
   generateIterator(node);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewAdditionalIterators::visit(const FNodeOwning& node) {
   generateIterator(node);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewAdditionalIterators::visit(const FNodeMerged& node) {
   generateIterator(node);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void ViewAdditionalIterators::visit(const FNodeReferencing& node) {
   generateIterator(node);
   TemporarySetter ts(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
