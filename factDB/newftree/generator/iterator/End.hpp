#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct End : public FIteratorGenerator {
   FWContainer currentList = "t.cl";

   End(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void End::visitRoot(const FNodeMerged& node) {
   if (iterator.hasReferencedIterator())
      return;
   out << fw::fmt("static {} end({}& t) {{", FTreeUtil::getIteratorName(iterator), FTreeTranslator(iterator.getOwner()).classname()) << fw::endl()
       << fw::fmt("{} i;", FTreeUtil::getIteratorName(iterator)) << fw::endl();
   visit(node.getOwningNode());
   out << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void End::visit(const FNodeOwning& node) {
   out << fw::fmt("i.{} = {}{}.end();", FTreeUtil(node).iteratorVar(), fw::condition(!node.isLeaf(), "--"), currentList) << fw::endl();

   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         TemporarySetter ts(currentList, fw::fmt("std::get<{}>(*i.{})", FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar()));
         apply(*child);
      }
   }
   if (!node.isLeaf())
      out << fw::fmt("++i.{};", FTreeUtil(node).iteratorVar()) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
