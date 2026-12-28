#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <queue>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVIncrement : public FIteratorGenerator {
   std::unordered_set<size_t> fixedNodes;
   std::unordered_set<size_t> variableNodes;
   struct QueueHelper {
      const FNode* parent;
      const FNode* child;
   };
   std::stack<QueueHelper> todos;
   size_t lowerRootNode;

   HTVIncrement(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {
      fixedNodes = iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots);

      for (auto& nodeId : iterator.getRequiredNodeIDs()) {
         if (!fixedNodes.contains(nodeId)) {
            variableNodes.insert(nodeId);
         }
      }
      lowerRootNode = iterator.getOwner().getInsertedNode()->getNodeId();
   }

   void visit(const FNodeOwning& node) override;
   void visitRoot(const FNodeMerged& node) override;

   void generateCode();
};
// ---------------------------------------------------------------------------------------------------
inline void HTVIncrement::visitRoot(const FNodeMerged& node) {
   if (!variableNodes.empty()) {
      out << fw::fmt("{}& operator++() {{", FTreeUtil::getHashtableViewName(iterator)) << fw::endl();
      if (variableNodes.contains(iterator.getOwner().getRootNode().getNodeId()))
         todos.emplace(nullptr, &iterator.getOwner().getRootNode());
      visit(node.getOwningNode());
      generateCode();
      out << "  return *this;" << fw::endl()
          << "}" << fw::endl();
   } else {
      out << fw::fmt("bool last = false;") << fw::endl()
          << fw::fmt("{}& operator++() {{ last = true; return *this; }}", FTreeUtil::getHashtableViewName(iterator)) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIncrement::generateCode() {
   if (todos.empty())
      return;
   auto cur = todos.top();
   todos.pop();

   FTreeUtil childUtil(*cur.child);
   FTreeUtil parentUtil(*cur.parent);

   out << fw::fmt("if (!{0}.isLast()) ++{0};", childUtil.iteratorVar()) << fw::endl()
       << fw::fmt("while ({}.isLast()) {{", childUtil.iteratorVar()) << fw::endl();

   auto isTodoEmpty = todos.empty();
   // do recursive call here
   generateCode();

   if (isTodoEmpty) {
      out << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl();
      // do not increment this node since it is the root node
   } else {
      assert(cur.parent != nullptr);
      if (lowerRootNode == cur.child->getNodeId()) {
         // restart, not begin: this node's cursor is the view's `lower`, which is exhausted at this
         // point. begin{}() would only rebind the pointer and leave isLast() true forever, silently
         // dropping every combination with a non-first position of the outer sibling.
         out << fw::fmt("{} = restart{}();", childUtil.iteratorVar(), cur.child->getNodeId()) << fw::endl();
      } else {
         out << fw::fmt("{} = begin{}({});", childUtil.iteratorVar(), cur.child->getNodeId(), parentUtil.iteratorVar()) << fw::endl();
      }
   }
   out << "}" << fw::endl()
       << fw::fmt("assert(!{}.isLast());", childUtil.iteratorVar()) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIncrement::visit(const FNodeOwning& node) {
   // generate stack of necessary nodes for increment in inverse order
   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         if (!fixedNodes.contains(child->getNodeId()))
            todos.emplace(&node, child.get());
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
