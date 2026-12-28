#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct GetIteratorVariable : public FIteratorGenerator {
   const FIterator* composedIterator = nullptr;

   GetIteratorVariable(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter){};
   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void GetIteratorVariable::visitRoot(const FNodeMerged& node) {
   out << fw::fmt("auto get{0}() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
   out << fw::fmt("auto get{0}Ref() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
   // if (iterator.getIteratedIUs().empty())
   //    return;
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void GetIteratorVariable::visit(const FNodeOwning& node) {
   auto useHTV = getHTVModeSetting();

   assert(isNodeRequired(node));
   if (isNodeInIteratorContained(node)) {
      if (useHTV == HTVMode::LAZY && composedIterator != nullptr) {
         out << fw::fmt("auto get{0}() const {{ return htv_{0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
         out << fw::fmt("auto& get{0}Ref() const {{ return htv_{0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      } else if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
         out << fw::fmt("auto get{0}() const {{ return htv_{0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
         out << fw::fmt("auto& get{0}Ref() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      } else {
         out << fw::fmt("auto get{0}() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
         out << fw::fmt("auto& get{0}Ref() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      }
   }

   TemporarySetter tsCI(composedIterator, composedIterator == nullptr && node.getComposed() != nullptr ? node.getComposed() : composedIterator);
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
