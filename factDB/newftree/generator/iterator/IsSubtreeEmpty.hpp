#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct IsSubtreeEmpty : public FIteratorGenerator {
   FWContainer comparator;
   const FIterator* composedIterator = nullptr;
   const FNode* parentNode = nullptr;
   IsSubtreeEmpty(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node: only it knows that its children's cursors wrap a chain entry
   void visit(const FNodeIndex& node) override { genCode(node); }
   void genCode(const FNode& node);
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void IsSubtreeEmpty::visitRoot(const FNodeMerged& node) {
   out << "bool isSubtreeEmpty() const { return false" << fw::pushSeparator(" || ", false, false);
   visit(node.getOwningNode());
   out << "; }" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
inline void IsSubtreeEmpty::genCode(const FNode& node) {
   TemporarySetter tsCI(composedIterator, composedIterator == nullptr ? node.getComposed() : composedIterator);
   if (isNodeInIteratorContained(node) && !node.isLeaf() && hasNotRequiredChild(node)) {
      if (getHTVModeSetting() != HTVMode::LAZY || composedIterator == node.getComposed()) {
         // below an index node iter<N> is an Iterate<N> around a chain cursor, so the element it points at
         // is one dereference further away than the plain *iter<N> this used to emit
         out << fw::separator() << fw::fmt("std::get<{}>({}) == 0", FTreeUtil::getSizeIdx(), FTreeUtil(node).elementOf(parentNode, FTreeUtil(node).iteratorVar()));
      }
   }
   TemporarySetter tsPN(parentNode, &node);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
