#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/IUSet.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/ir/IRRef.hpp"
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// One node of a factorized tree, as flat data. The kind is a field, not a class, so every reader sees the node's real
// kind: no default forwarding can make an Index node look like an Owning one.
// ---------------------------------------------------------------------------------------------------
struct IRNode {
   enum class Kind : uint8_t { Owning,
                               Merged,
                               Reference,
                               Index };

   Kind kind = Kind::Owning;

   NodeRef self;
   NodeRef parent; // invalid for the root
   std::vector<NodeRef> children;

   /// The IUs held here; ius.front() is the pivot, which is what identifies the node across trees.
   OrderedIUSet ius;

   /// Set for an Index node and for a Reference onto one.
   const FIterator* indexIterator = nullptr;
   /// Resolved form of the above, invalid when the owning tree is not part of this program.
   IterRef indexIter;

   /// Provenance: the nodes in the before-trees this one was built from (FNode::getCollectedNodes()).
   std::vector<NodeRef> collectedNodes;
   /// The child along the merge path (FNode::getMergedNode()), invalid if none.
   NodeRef mergedChild;

   uint32_t depth = 0;
   bool needsLock = false;
   bool referencesIndexNode = false;

   /// The FNode id this was lowered from, for generated names, graphviz and cross-checks; not an identity, which is
   /// NodeRef.
   FNode::NodeIdType legacyId = 0;
   const FNode* origin = nullptr;

   [[nodiscard]] bool isLeaf() const { return children.empty(); }
   [[nodiscard]] const IU* pivot() const { return ius.empty() ? nullptr : ius.front(); }
};
// ---------------------------------------------------------------------------------------------------
inline const char* toString(IRNode::Kind kind) {
   switch (kind) {
      case IRNode::Kind::Owning: return "Owning";
      case IRNode::Kind::Merged: return "Merged";
      case IRNode::Kind::Reference: return "Reference";
      case IRNode::Kind::Index: return "Index";
   }
   return "?";
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
