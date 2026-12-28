#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct IsLast : public FIteratorGenerator {
   const FIterator* composedIterator = nullptr;
   IsLast(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter){};

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void IsLast::visitRoot(const FNodeMerged& node) {
   out << "bool isLast() const { return true" << fw::pushSeparator(" && ", false, false);
   visit(node.getOwningNode());
   out << "; }" << fw::endl() << fw::popSeparator();

   out << "bool isAnyLast() const { return false" << fw::pushSeparator(" || ", false, false);
   visit(node.getOwningNode());
   out << "; }" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
inline void IsLast::visit(const FNodeOwning& node) {
   if (getHTVModeSetting() == HTVMode::LAZY && composedIterator != nullptr) {
      out << fw::separator() << fw::fmt("htv_{0}.isLast()", FTreeUtil(node).iteratorVar());
   } else if (isNodeInIteratorContained(node)) {
      out << fw::separator() << FTreeUtil(node).iteratorVar() << ".isLast()";
   }
   TemporarySetter tsCI(composedIterator, composedIterator == nullptr ? node.getComposed() : composedIterator);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
