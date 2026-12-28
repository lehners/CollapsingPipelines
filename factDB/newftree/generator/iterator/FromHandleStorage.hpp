#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct FromHandleStorage : public FIteratorGenerator {
   FWContainer currentList = fw::nop();
   std::unordered_set<size_t> nodeIdsInHandleStorage;

   const FIterator* composedIterator = nullptr;
   bool isReferencedSubtree = false;
   const FNode* parentNode = nullptr;

   FromHandleStorage(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { genCode(node); }

   void visitRoot(const FNodeMerged& node) override;

   void genCode(const FNode& node);
};
// ---------------------------------------------------------------------------------------------------
inline void FromHandleStorage::visitRoot(const FNodeMerged& node) {
   if (iterator.hasReferencedIterator())
      return;

   const FNode* curNode = &node;
   while (curNode != nullptr) {
      nodeIdsInHandleStorage.insert(curNode->getNodeId());
      curNode = curNode->getMergedNode();
   }

   if (!isNodeRequired(node) && node != iterator.getOwner().getRootNode())
      return;
   out << fw::fmt("static {} fromHandleStorage(const HandleStorage& hs) {{", FTreeUtil::getIteratorName(iterator)) << fw::endl()
       << fw::fmt("{} iter;", FTreeUtil::getIteratorName(iterator)) << fw::endl();

   visit(node.getOwningNode());

   out << fw::fmt("  return iter;") << fw::endl()
       << fw::fmt("}}") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void FromHandleStorage::genCode(const FNode& node) {
   auto useHTV = getHTVModeSetting();
   if (nodeIdsInHandleStorage.contains(node.getNodeId())) {
      out << fw::fmt("iter.{} = hs.handle{};", FTreeUtil(node).iteratorVar(), node.getNodeId()) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
      auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
      out << fw::fmt("iter.{} = {}.begin();", FTreeUtil(node).iteratorVar(), currentList) << fw::endl()
          << fw::fmt("iter.htvCopy{} = std::make_unique<{}>(std::get<1>(*iter.{}));", node.getNodeId(), FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("iter.htv_{} = iter.htvCopy{}->begin{}();", FTreeUtil(node).iteratorVar(), node.getNodeId(), referenceID) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && composedIterator != nullptr) {
      auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, node);
      out << fw::fmt("iter.htv_{} = {}::begin{}(iter.htv_{});", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedIterator), referenceID, FTreeUtil(*parentNode).iteratorVar()) << fw::endl();
   } else {
      assert(!currentList.isNOP());
      out << fw::fmt("iter.{} = {};", FTreeUtil(node).iteratorVar(), FTreeUtil(node).beginFrom(parentNode, FWContainer(currentList))) << fw::endl();
   }

   // Evaluated while parentNode is still this node's own parent, which is what decides whether iter<N> is a
   // bare list cursor or an Iterate<N> wrapping a chain cursor -- the stored element is one dereference
   // further in for the latter. beginFrom above already draws the same distinction.
   auto element = FTreeUtil(node).elementOf(parentNode, fw::fmt("iter.{}", FTreeUtil(node).iteratorVar()));
   TemporarySetter tsCI(composedIterator, node.getComposed() != nullptr ? node.getComposed() : composedIterator);
   TemporarySetter tsRS(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsPN(parentNode, &node);

   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child) && node.type != FNode::Reference) {
         TemporarySetter ts(currentList, FTreeUtil(node).childList(iterator.getOwner(), *child, FWContainer(element)));
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
