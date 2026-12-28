#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct IteratorVars : public FIteratorGenerator {
   FWContainer prefix = fw::nop();
   const FNode* curParent = nullptr;
   size_t childIdx = 0;
   bool isRoot = true;

   const FIterator* composedIterator = nullptr;
   bool isReferencedSubtree = false;

   IteratorVars(FileWriter& o, const FIterator& iter, FWContainer prefixP = fw::nop()) : FIteratorGenerator(o, iter), prefix(std::move(prefixP)) {};

   void visitRoot(const FNodeMerged& node) override {
      isRoot = true;
      visit(node.getOwningNode());
   }

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }

   void genCode(const FNode& node) {
      auto useHTV = getHTVModeSetting();
      // always use iterator for the root node, required for the size calculation
      if (isRoot || isNodeInIteratorContained(node)) {
         if (useHTV == HTVMode::LAZY && prefix.isNOP() && composedIterator != nullptr) {
            out << fw::fmt("{}::Iterator htv_{};", FTreeUtil(node).listType(), FTreeUtil(node).iteratorVar()) << fw::endl();
         } else if (prefix.isNOP()) {
            out << fw::fmt("{}::Iterator {} = {{}};", FTreeUtil(node).listType(), FTreeUtil(node).iteratorVar()) << fw::endl();
         } else {
            out << fw::fmt("{}::{}::Iterator {} = {{}};", prefix, FTreeUtil(node).listType(), FTreeUtil(node).iteratorVar()) << fw::endl();
         }

         if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
            auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
            if (prefix.isNOP())
               out << fw::fmt("std::unique_ptr<{}> htvCopy{};", FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), node.getNodeId()) << fw::endl();
            out << fw::fmt("{}::Iterate{} htv_{};", FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), referenceID, FTreeUtil(node).iteratorVar()) << fw::endl();
         }
      }
      TemporarySetter<const FNode*> ts(curParent, &node);
      TemporarySetter tsRS(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
      TemporarySetter tsCI(composedIterator, composedIterator == nullptr ? node.getComposed() : composedIterator);
      isRoot = false;
      enumerateRequiredChildren(node, childIdx);
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
