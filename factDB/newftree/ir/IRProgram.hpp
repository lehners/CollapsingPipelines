#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRTree.hpp"
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Owns every tree reachable from the roots it was lowered from (trees name trees: a merge its inputs, an index node
/// its indexed tree). Inputs are lowered first, so a TreeRef never dangles.
struct IRProgram {
   std::vector<IRTree> trees;

   /// Diagnostics from lowering. Non-zero values mean the IR is not a faithful mirror of the FTree graph.
   struct Diagnostics {
      size_t unresolvedCollectedNodes = 0; ///< getCollectedNodes() pointer outside the lowered program
      size_t unresolvedIterators = 0; ///< index iterator whose owner tree was not lowered
      size_t unresolvedRequiredNodes = 0; ///< FIterator required id naming no node of its own tree

      [[nodiscard]] bool clean() const {
         return unresolvedCollectedNodes == 0 && unresolvedIterators == 0 &&
            unresolvedRequiredNodes == 0;
      }
   } diagnostics;

   [[nodiscard]] const IRTree& operator[](TreeRef ref) const {
      assert(ref.valid() && ref.idx < trees.size());
      return trees[ref.idx];
   }
   [[nodiscard]] IRTree& operator[](TreeRef ref) {
      assert(ref.valid() && ref.idx < trees.size());
      return trees[ref.idx];
   }
   [[nodiscard]] const IRNode& operator[](NodeRef ref) const { return trees[ref.tree][ref]; }
   [[nodiscard]] IRNode& operator[](NodeRef ref) { return trees[ref.tree][ref]; }
   [[nodiscard]] const IRIterator& operator[](IterRef ref) const { return trees[ref.tree][ref]; }

   /// The node in `target` that corresponds to `node`, by pivot IU -- independent of merge distance, unlike
   /// getCollectedNodes().front(). Invalid when the pivot is not in `target`.
   [[nodiscard]] NodeRef translate(NodeRef node, TreeRef target) const;

   /// The merge input of `mergedTree` holding `node`, by pivot: the upper half when topTree has the node's counterpart
   /// (translate), else the lower. The one answer to "which half" for a node of the merged tree itself.
   [[nodiscard]] Half halfOf(TreeRef mergedTree, NodeRef node) const { return (*this)[mergedTree].half(translate(node, (*this)[mergedTree].topTree).valid()); }
   /// `node`'s counterpart one merge step down: in topTree, else in lowerTree; invalid in neither. Its owner() is the
   /// half it was found in.
   [[nodiscard]] NodeRef stepDown(TreeRef mergedTree, NodeRef node) const {
      const NodeRef inTop = translate(node, (*this)[mergedTree].topTree);
      return inTop.valid() ? inTop : translate(node, (*this)[mergedTree].lowerTree);
   }

   /// Which merge input of `mergedTree` contains `node`, compared by IUs and children (FTree::containsNode): its
   /// topTree, else its lowerTree. For a node of the view itself use halfOf: this can name the wrong half there.
   [[nodiscard]] TreeRef owningHalf(TreeRef mergedTree, NodeRef node) const;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
