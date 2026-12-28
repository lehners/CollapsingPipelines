#include "factDB/newftree/ir/Lower.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/FIterator.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/FTree.hpp"
#include <stdexcept>
#include <string>
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
IRNode::Kind toKind(FNode::FactorizedNodeType type) {
   switch (type) {
      case FNode::Reference: return IRNode::Kind::Reference;
      case FNode::Owning: return IRNode::Kind::Owning;
      case FNode::Merged: return IRNode::Kind::Merged;
      case FNode::Index: return IRNode::Kind::Index;
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
struct Lowering {
   IRProgram& program;
   std::unordered_map<const FTree*, TreeRef> treeByPtr;
   std::unordered_map<const FNode*, NodeRef> nodeByPtr;
   std::unordered_map<const FIterator*, IterRef> iterByPtr;

   explicit Lowering(IRProgram& p) : program(p) { indexExisting(); }

   /// Rebuilds the pointer maps from what the program already holds, so several plan roots can be lowered
   /// into one arena without the caller carrying state between calls.
   void indexExisting();
   void registerNode(const FNode& node, NodeRef ref);

   TreeRef lower(const FTree& tree);
   NodeRef walk(IRTree& tree, const FNode& node, NodeRef parent, uint32_t depth,
                std::unordered_map<FNode::NodeIdType, NodeRef>& byLegacyId);
   void buildIterators(IRTree& tree, const FTree& source,
                       const std::unordered_map<FNode::NodeIdType, NodeRef>& byLegacyId);
   void resolveNodeRefs(IRTree& tree);
   void resolveTreeRefs(IRTree& tree, const FTree& source);

   [[nodiscard]] NodeRef lookup(const FNode* node) const {
      if (node == nullptr)
         return {};
      auto it = nodeByPtr.find(node);
      return it == nodeByPtr.end() ? NodeRef{} : it->second;
   }
   [[nodiscard]] IterRef lookup(const FIterator* iter) const {
      if (iter == nullptr)
         return {};
      auto it = iterByPtr.find(iter);
      return it == iterByPtr.end() ? IterRef{} : it->second;
   }
};
// ---------------------------------------------------------------------------------------------------
void Lowering::registerNode(const FNode& node, NodeRef ref) {
   nodeByPtr[&node] = ref;
   // An index node's collected node is the inner owning node of a merged node, so registering that alias lets
   // index provenance resolve. Not for Reference/Index nodes: their owning node is another tree's root.
   if (node.type == FNode::Merged)
      nodeByPtr[&node.getOwningNode()] = ref;
}
// ---------------------------------------------------------------------------------------------------
void Lowering::indexExisting() {
   for (auto& tree : program.trees) {
      if (tree.origin != nullptr)
         treeByPtr[tree.origin] = tree.self;
      for (auto& node : tree.nodes)
         if (node.origin != nullptr)
            registerNode(*node.origin, node.self);
      for (auto& iter : tree.iterators)
         if (iter.origin != nullptr)
            iterByPtr[iter.origin] = iter.self;
   }
}
// ---------------------------------------------------------------------------------------------------
NodeRef Lowering::walk(IRTree& tree, const FNode& node, NodeRef parent, uint32_t depth,
                       std::unordered_map<FNode::NodeIdType, NodeRef>& byLegacyId) {
   const auto idx = static_cast<uint32_t>(tree.nodes.size());
   const NodeRef ref{tree.self.idx, idx};

   IRNode irNode;
   irNode.kind = toKind(node.type);
   irNode.self = ref;
   irNode.parent = parent;
   irNode.ius = node.getIUs();
   irNode.indexIterator = node.getIndexIterator();
   irNode.depth = depth;
   irNode.needsLock = node.needsLock();
   irNode.referencesIndexNode = node.referencesIndexNode();
   irNode.legacyId = node.getNodeId();
   irNode.origin = &node;
   tree.nodes.push_back(std::move(irNode));
   tree.preorder.push_back(ref);

   registerNode(node, ref);
   // A Reference node's children are the referenced node's, so a plan sharing a subtree through two Reference
   // paths would lower it twice under one legacyId; every emitter names members by legacyId.
   if (!byLegacyId.emplace(node.getNodeId(), ref).second)
      throw std::logic_error("lowering FactorizedTable" + std::to_string(tree.legacyRootId) + ": node " + std::to_string(node.getNodeId()) +
                             " is reached twice (a subtree shared through two Reference paths)");

   std::vector<NodeRef> children;
   children.reserve(node.getChildren().size());
   for (const auto& child : node.getChildren())
      children.push_back(walk(tree, *child, ref, depth + 1, byLegacyId));
   tree.nodes[idx].children = std::move(children); // after recursion: the vector may have reallocated

   return ref;
}
// ---------------------------------------------------------------------------------------------------
void Lowering::buildIterators(IRTree& tree, const FTree& source, const std::unordered_map<FNode::NodeIdType, NodeRef>& byLegacyId) {
   uint32_t idx = 0;
   for (const FIterator& iter : source.getIterators()) {
      IRIterator irIter;
      irIter.self = IterRef{tree.self.idx, idx};
      irIter.iteratedIUs = iter.getIteratedIUs();
      irIter.hashKeyIUs = iter.getHashKeyIUs();
      irIter.legacyId = iter.getIteratorID();
      irIter.origin = &iter;
      for (auto nodeId : iter.getRequiredNodeIDs()) {
         if (auto it = byLegacyId.find(nodeId); it != byLegacyId.end())
            irIter.required.push_back(it->second);
         else
            ++program.diagnostics.unresolvedRequiredNodes; // a required id naming no node of this tree
      }
      for (auto nodeId : iter.getTransitiveAvailableNodes(getHTVModeSetting()))
         if (auto it = byLegacyId.find(nodeId); it != byLegacyId.end())
            irIter.fixed.insert(it->second);
      tree.iterators.push_back(std::move(irIter));
      iterByPtr[&iter] = IterRef{tree.self.idx, idx};
      ++idx;
   }
   // referenced iterators only after all of this tree's iterators are registered: a subiterator may
   // reference a sibling of the same tree
   for (size_t i = 0; i != tree.iterators.size(); ++i)
      tree.iterators[i].referenced = lookup(tree.iterators[i].origin->getReferencedIteratorPtr());
}
// ---------------------------------------------------------------------------------------------------
void Lowering::resolveNodeRefs(IRTree& tree) {
   for (auto& node : tree.nodes) {
      for (const FNode* collected : node.origin->getCollectedNodes()) {
         const NodeRef ref = lookup(collected);
         if (ref.valid())
            node.collectedNodes.push_back(ref);
         else
            ++program.diagnostics.unresolvedCollectedNodes;
      }
      node.mergedChild = lookup(node.origin->getMergedNode());

      node.indexIter = lookup(node.indexIterator);
      if (node.indexIterator != nullptr && !node.indexIter.valid())
         ++program.diagnostics.unresolvedIterators;
   }
}
// ---------------------------------------------------------------------------------------------------
void Lowering::resolveTreeRefs(IRTree& tree, const FTree& source) {
   tree.wasMerged = source.wasMerged();
   tree.lowerIsHashtableValue = source.isLowerHashtableValue();
   tree.isComposed = source.isComposedTree();
   tree.tableScan = source.getTableScan();
   const auto lookupTree = [&](const FTree* t) {
      if (t == nullptr)
         return TreeRef{};
      auto it = treeByPtr.find(t);
      return it == treeByPtr.end() ? TreeRef{} : it->second;
   };
   tree.topTree = lookupTree(source.getTopTree());
   tree.lowerTree = lookupTree(source.getLowerTree());
   tree.topIter = lookup(source.getTopIterator());
   tree.lowerIter = lookup(source.getLowerIterator());
   tree.mergingIter = lookup(source.getMergingIterator());

   // getLastMergedNode() asserts wasMerged(); a base tree has neither a merge path nor an inserted node
   if (tree.wasMerged) {
      tree.bottomInsert = source.isBottomInsert();
      if (const FNode* lastMerged = source.getLastMergedNode(); lastMerged != nullptr) {
         tree.lastMergedNode = lookup(lastMerged);
         tree.insertedNode = lookup(source.getInsertedNode());
      }
   }
}
// ---------------------------------------------------------------------------------------------------
TreeRef Lowering::lower(const FTree& source) {
   if (auto it = treeByPtr.find(&source); it != treeByPtr.end())
      return it->second;

   // inputs first: a merged tree names its two inputs, so their TreeRefs have to exist before this tree can
   // reference them
   if (source.wasMerged()) {
      lower(*source.getTopTree());
      lower(*source.getLowerTree());
   }

   IRTree tree;
   tree.self = TreeRef{static_cast<uint32_t>(program.trees.size())};
   tree.origin = &source;
   tree.legacyRootId = source.getRootNode().getNodeId();

   std::unordered_map<FNode::NodeIdType, NodeRef> byLegacyId;
   tree.root = walk(tree, source.getRootNode(), NodeRef{}, 0, byLegacyId);
   buildIterators(tree, source, byLegacyId);
   resolveNodeRefs(tree);
   resolveTreeRefs(tree, source);

   const TreeRef ref = tree.self;
   treeByPtr[&source] = ref;
   program.trees.push_back(std::move(tree));
   return ref;
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
IRProgram factDB::ir::lower(const FTree& root) {
   IRProgram program;
   Lowering(program).lower(root);
   return program;
}
// ---------------------------------------------------------------------------------------------------
TreeRef factDB::ir::lowerInto(IRProgram& program, const FTree& root) {
   return Lowering(program).lower(root);
}
// ---------------------------------------------------------------------------------------------------
