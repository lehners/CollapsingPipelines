#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewDereference : public FIteratorGenerator {
   FWContainer comparator;
   ViewDereference(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void ViewDereference::visitRoot(const FNodeMerged& node) {
   out << "auto operator*() const {" << fw::endl();
   visit(node.getOwningNode());
   out << fw::fmt("return std::tie({});", fw::iter(iterator.getIteratedIUs())) << fw::endl();
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void ViewDereference::visit(const FNodeOwning& node) {
   auto iterTranslator = FIteratorTranslator(iterator);
   for (auto& iu : node.getIUs()) {
      if (iterator.getIteratedIUs().contains(iu))
         out << fw::fmt("auto& {} = get<{}::{}>();", iu, FTreeTranslator(iterator.getOwner()).classname(), iu) << fw::endl();
   }
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
