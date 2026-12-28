#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/FTree.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
NodeRef IRTree::findByPivot(const IU& pivot) const {
   // `nodes` is stored parent-before-child, so a forward scan is a preorder walk: the first node containing the IU wins.
   for (size_t i = 0; i != nodes.size(); ++i)
      if (nodes[i].ius.contains(pivot))
         return NodeRef{self.idx, static_cast<uint32_t>(i)};
   return {};
}
// ---------------------------------------------------------------------------------------------------
NodeRef IRProgram::translate(NodeRef node, TreeRef target) const {
   if (!node.valid() || !target.valid())
      return {};
   const IU* pivot = (*this)[node].pivot();
   if (pivot == nullptr)
      return {};
   return (*this)[target].findByPivot(*pivot);
}
// ---------------------------------------------------------------------------------------------------
TreeRef IRProgram::owningHalf(TreeRef mergedTree, NodeRef node) const {
   const IRTree& tree = (*this)[mergedTree];
   const FNode* origin = (*this)[node].origin;
   if (origin != nullptr && tree.topTree.valid()) {
      const FTree* top = (*this)[tree.topTree].origin;
      if (top != nullptr && top->containsNode(*origin))
         return tree.topTree;
   }
   return tree.lowerTree;
}
// ---------------------------------------------------------------------------------------------------
