#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct Begin : public FIteratorGenerator {
   FWContainer currentList = "t.cl";
   bool isRoot = true;

   const FIterator* composedIterator = nullptr;
   bool isReferencedSubtree = false;
   const FNode* parentNode = nullptr;

   Begin(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { genCode(node); }

   void visitRoot(const FNodeMerged& node) override;

   void genCode(const FNode& node);
};
// ---------------------------------------------------------------------------------------------------
inline void Begin::visitRoot(const FNodeMerged& node) {
   if (iterator.hasReferencedIterator())
      return;
   out << fw::fmt("static {} begin({}& t, size_t offset=0) {{", FTreeUtil::getIteratorName(iterator), FTreeTranslator(iterator.getOwner()).classname()) << fw::endl()
       << fw::fmt("{} i;", FTreeUtil::getIteratorName(iterator)) << fw::endl();
   visit(node.getOwningNode());
   out << "if (i.isAnyLast()) ++i;" << fw::endl()
       << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void Begin::genCode(const FNode& node) {
   auto useHTV = getHTVModeSetting();
   if (useHTV == HTVMode::LAZY && node.getComposed() == nullptr && composedIterator != nullptr) {
      assert(!isRoot);
      auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, node);
      out << fw::fmt("i.htv_{} = {}::begin{}(i.htv_{});", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedIterator), referenceID, FTreeUtil(*parentNode).iteratorVar()) << fw::endl();
   } else {
      out << fw::fmt("i.{} = {}{};", FTreeUtil(node).iteratorVar(), FTreeUtil(node).beginFrom(parentNode, FWContainer(currentList)), isRoot ? " + offset" : "") << fw::endl();
   }
   if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
      auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
      out << fw::fmt("if (!i.{}.isLast()) {{", FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("i.htv_{0} = std::get<1>(*i.{0}).begin{1}();", FTreeUtil(node).iteratorVar(), referenceID) << fw::endl();
   }
   out << "if (!i.isLast()) [[likely]] {" << fw::endl();

   isRoot = false;
   // Evaluated while parentNode is still this node's own parent: an index-backed parent makes iter<N> an
   // Iterate<N> wrapping a chain cursor rather than a bare cursor, so reaching the element needs one more
   // dereference. A hardcoded *i.iter<N> silently indexed the cursor instead of the tuple it points at.
   auto element = FTreeUtil(node).elementOf(parentNode, fw::fmt("i.{}", FTreeUtil(node).iteratorVar()));
   TemporarySetter tsCI(composedIterator, node.getComposed() != nullptr ? node.getComposed() : composedIterator);
   TemporarySetter tsRS(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsPN(parentNode, &node);
   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         TemporarySetter ts(currentList, FTreeUtil(node).childList(iterator.getOwner(), *child, FWContainer(element)));
         apply(*child);
      }
   }
   if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
      out << "}" << fw::endl();
   }
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
