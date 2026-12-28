#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRIterator.hpp"
#include "factDB/newftree/ir/IRNode.hpp"
#include <cassert>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
class FTree;
namespace algebra {
class TableScan;
} // namespace algebra
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// One merge input of a merged tree: the tree, the iterator the merge reads it with, and the member a view iterator
/// holds it in.
struct Half {
   bool upper = false;
   TreeRef tree;
   IterRef iter;
   [[nodiscard]] const char* member() const { return upper ? "upper" : "lower"; }
};
// ---------------------------------------------------------------------------------------------------
/// One factorized relation, flattened. `nodes` is parent-before-child: forwards a preorder, backwards every descendant
/// before its ancestor (a parent's list type names its children's).
struct IRTree {
   TreeRef self;

   std::vector<IRNode> nodes;
   NodeRef root;
   std::vector<IRIterator> iterators;

   /// Merge history, mirrored from FTree. `wasMerged` is false for a base tree, in which case the tree/iter
   /// refs below are invalid.
   bool wasMerged = false;
   bool isComposed = false;
   /// Built by a bottom insert (FTree::isBottomInsert): the probe side is inserted below the build side's elements.
   bool bottomInsert = false;
   TreeRef topTree, lowerTree;
   IterRef topIter, lowerIter, mergingIter;
   /// Merged by a TopInsert: `lowerIter` is what the join's hashtable stores per entry (FTree::isLowerHashtableValue).
   bool lowerIsHashtableValue = false;
   NodeRef insertedNode, lastMergedNode;

   /// Single-node (table scan) trees only: their SingleNodeTree and PBEnum span the table's full column list, the type
   /// the schema compiler's toFIterator() hands to fromTblIterator().
   const algebra::TableScan* tableScan = nullptr;

   /// Node refs in preorder, so a traversal is a loop over data rather than a recursion carrying mutable state.
   std::vector<NodeRef> preorder;

   size_t legacyRootId = 0; // the FNode id of the root, which names the generated struct
   const FTree* origin = nullptr;

   [[nodiscard]] const IRNode& operator[](NodeRef ref) const {
      assert(ref.valid() && ref.tree == self.idx && ref.idx < nodes.size());
      return nodes[ref.idx];
   }
   [[nodiscard]] IRNode& operator[](NodeRef ref) {
      assert(ref.valid() && ref.tree == self.idx && ref.idx < nodes.size());
      return nodes[ref.idx];
   }
   [[nodiscard]] const IRIterator& operator[](IterRef ref) const {
      assert(ref.valid() && ref.tree == self.idx && ref.idx < iterators.size());
      return iterators[ref.idx];
   }

   /// The upper (topTree, topIter) or lower (lowerTree, lowerIter) merge input.
   [[nodiscard]] Half half(bool upper) const { return {upper, upper ? topTree : lowerTree, upper ? topIter : lowerIter}; }

   /// The first node in preorder whose IUs contain `pivot`; IRProgram::translate maps a node between trees through
   /// it.
   [[nodiscard]] NodeRef findByPivot(const IU& pivot) const;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
