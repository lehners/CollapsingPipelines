#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/FTree.hpp"
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::isNodeRequiredByReferenceIterator(const IRProgram& program, IterRef iter, NodeRef node) {
   IterRef cur = program[iter].referenced;
   while (cur.valid()) {
      if (program[cur].isRequired(node))
         return true;
      cur = program[cur].referenced;
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::isNodeRequired(const IRProgram& program, IterRef iter, NodeRef node) {
   return program[iter].isRequired(node) || isNodeRequiredByReferenceIterator(program, iter, node);
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::referencedChainRequiresNothing(const IRProgram& program, IterRef iter) {
   IterRef cur = program[iter].referenced;
   if (!cur.valid())
      return false;
   while (cur.valid()) {
      if (!program[cur].required.empty())
         return false;
      cur = program[cur].referenced;
   }
   return true;
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::isViewChainRoot(const IRProgram& program, NodeRef ref) {
   const IRTree& owner = program[ref.owner()];
   return program[ref].kind == IRNode::Kind::Index && owner.isComposed && owner.insertedNode == ref;
}
// ---------------------------------------------------------------------------------------------------
NodeRef factDB::ir::findHTVChainRoot(const IRProgram& program, NodeRef ref) {
   while (true) {
      const IRNode& n = program[ref];
      if (n.kind == IRNode::Kind::Index) {
         // A real tree's ChainList (also one a view inherited) is not a view chain: to the callers' HTV questions it is
         // ordinary storage, aliased by views and adopted by append and insert with `.merge()`.
         return isViewChainRoot(program, ref) ? ref : NodeRef{};
      }
      const bool singleValuedHop = (n.kind == IRNode::Kind::Reference && !n.collectedNodes.empty()) ||
         (n.kind == IRNode::Kind::Merged && n.collectedNodes.size() == 1);
      if (!singleValuedHop)
         return {};
      ref = n.collectedNodes.front();
   }
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::isChainLiveFrom(const IRProgram& program, TreeRef reading, NodeRef chainRoot) {
   const TreeRef target = chainRoot.owner();
   // Depth-first over the merge structure; the target lies in at most one half of each merge.
   const auto live = [&](const auto& self, TreeRef cur) -> bool {
      if (cur == target)
         return true;
      const IRTree& tree = program[cur];
      if (!tree.isComposed)
         return false; // a real tree: its nodes own their storage, any chain below ended here
      return (tree.topTree.valid() && self(self, tree.topTree)) || (tree.lowerTree.valid() && self(self, tree.lowerTree));
   };
   return live(live, reading);
}
// ---------------------------------------------------------------------------------------------------
NodeRef factDB::ir::findWrappedHTVChainRoot(const IRProgram& program, const IRTree& tree, NodeRef ref, bool isReferencedSubtree) {
   const IRNode& node = program[ref];
   const bool haveCollected = !node.collectedNodes.empty();
   const NodeRef named = isReferencedSubtree || !haveCollected ? ref : node.collectedNodes.front();
   if (const NodeRef found = findHTVChainRoot(program, named); found.valid())
      return found;
   const NodeRef translated = program.stepDown(tree.self, ref);
   return translated.valid() ? findHTVChainRoot(program, translated) : NodeRef{};
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::isChainRootRequiredByOwnTree(const IRProgram& program, NodeRef indexNode) {
   const IRTree& ownTree = program[indexNode.owner()];
   if (ownTree.iterators.empty())
      return false;
   return isNodeRequired(program, ownTree.iterators.front().self, indexNode);
}
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::hasOwnStorage(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode) {
   TreeRef currentTree = tree.self;
   NodeRef currentRef = ref;
   while (true) {
      const NodeRef translated = program.stepDown(currentTree, currentRef);
      const TreeRef nextTree = translated.owner();
      if (!translated.valid() || nextTree == currentTree)
         return true; // no further progress -- assume real storage, matching an ordinary non-chain node
      const IRTree& owner = program[nextTree];
      if (!owner.isComposed)
         return true; // reached real, materialized storage
      if (owner.origin != nullptr && owner.origin->getChainFlatNodes(mode).contains(program[translated].legacyId))
         return false; // flat within this tree -- no storage of its own
      currentTree = nextTree;
      currentRef = translated;
   }
}
// ---------------------------------------------------------------------------------------------------
