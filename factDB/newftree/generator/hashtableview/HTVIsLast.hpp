#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVIsLast : public FIteratorGenerator {
   std::unordered_set<size_t> availableNodes;
   bool hasFlag = true;

   HTVIsLast(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter), availableNodes(iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots)) {}

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void HTVIsLast::visitRoot(const FNodeMerged& node) {
   out << "bool isLast() const { return upper.isLast() || ("
       << fw::pushSeparator(" && ", false, true);
   recurseRequiredChildren(node);
   if (hasFlag)
      out << fw::separator() << "last";
   out << fw::popSeparator() << "); }" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIsLast::visit(const FNodeOwning& node) {
   if (!availableNodes.contains(node.getNodeId())) {
      assert(isNodeRequired(node));
      out << fw::separator() << FTreeUtil(node).iteratorVar() << ".isLast()";
      hasFlag = false;
   }
   recurseRequiredChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
