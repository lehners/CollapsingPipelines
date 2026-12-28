#include "factDB/newftree/ir/IRViewQuery.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
bool factDB::ir::declaresGetIterRef(const IRResolution& res, TreeRef treeRef, IterRef iterRef, NodeRef ref) {
   const IRProgram& program = res.program();
   const IRTree& tree = program[treeRef];
   if (!tree.isComposed) {
      // a node of another tree (collected nodes cross trees) walks off that tree's root: not declared here
      for (NodeRef n = ref; n != tree.root; n = program[n].parent)
         if (!n.valid() || !isNodeRequired(program, iterRef, n))
            return false;
      return true;
   }
   const LayoutMap& layout = res.layout(treeRef);
   const auto it = layout.find(ref);
   if (it == layout.end())
      return false;
   if (ref == tree.insertedNode && res.isChainBacked(tree))
      return true;
   const bool required = isNodeRequired(program, iterRef, ref);
   const bool available = it->second.pinned;
   if (required && !available)
      return true;
   if (!available || program[ref].kind == IRNode::Kind::Owning)
      return false;
   // The forwarding branch exists only if every forwarded accessor does, recursively through composed halves.
   const auto& collected = program[ref].collectedNodes;
   if (collected.empty())
      return false;
   // The half by the node's own pivot (halfOf), as emitViewGetIteratorRefBody decides it (owningHalf on a collected
   // node can name the wrong half).
   const Half half = program.halfOf(tree.self, ref);
   if (!half.tree.valid() || !half.iter.valid())
      return false;
   for (NodeRef c : collected) {
      const NodeRef inHalf = program.translate(c, half.tree);
      if (!declaresGetIterRef(res, half.tree, half.iter, inHalf.valid() ? inHalf : c))
         return false;
   }
   return true;
}
// ---------------------------------------------------------------------------------------------------
