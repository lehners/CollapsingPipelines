#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct FromReferencedIterator : public FIteratorGenerator {
   FWContainer currentList;
   bool isRoot = true;
   const FNode* parentNode = nullptr;

   FromReferencedIterator(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { genCode(node); }

   void visitRoot(const FNodeMerged& node) override;

   void genCode(const FNode& node);
};
// ---------------------------------------------------------------------------------------------------
inline void FromReferencedIterator::visitRoot(const FNodeMerged& node) {
   if (!iterator.hasReferencedIterator())
      return;
   isRoot = true;
   out << fw::fmt("static {} fromReferencedIterator(const {}& r) {{", FTreeUtil::getIteratorName(iterator), FTreeUtil::getIteratorName(iterator.getReferencedIterator())) << fw::endl()
       << fw::fmt("{} i;", FTreeUtil::getIteratorName(iterator)) << fw::endl()
       << fw::fmt("i.{0} = r.get{0}();", FTreeUtil(node).iteratorVar()) << fw::endl();
   apply(node);
   out << "if (i.isAnyLast()) ++i;" << fw::endl()
       << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void FromReferencedIterator::genCode(const FNode& node) {
   if (!isRoot && isNodeInIteratorContained(node)) {
      if (isNodeRequiredByReferenceIterator(node)) {
         out << fw::fmt("i.{0} = r.get{0}();", FTreeUtil(node).iteratorVar()) << fw::endl();
      } else if (!currentList.isNOP()) {
         out << fw::fmt("i.{} = {};", FTreeUtil(node).iteratorVar(), FTreeUtil(node).beginFrom(parentNode, FWContainer(currentList))) << fw::endl();
      }
   }

   isRoot = false;
   // Same idiom as Begin::genCode: an index-backed parent stores a chain entry, so its child list is reached
   // through the stored iterator rather than by tuple index, and the child's cursor has to be wrapped in its
   // own ListType. Reproducing the plain std::get<childIdx>(*iter) here broke as soon as a required child
   // sat below an index node. elementOf is evaluated while parentNode is still this node's own parent,
   // because it is that parent that decides whether iter<N> is a bare cursor or an Iterate<N> around one.
   auto element = FTreeUtil(node).elementOf(parentNode, fw::fmt("i.{}", FTreeUtil(node).iteratorVar()));
   TemporarySetter tsPN(parentNode, &node);
   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         TemporarySetter ts(currentList, FTreeUtil(node).childList(iterator.getOwner(), *child, FWContainer(element)));
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
