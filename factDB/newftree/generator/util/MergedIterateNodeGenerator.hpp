#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <cassert>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
// Common scaffolding for the two `Iterate<N>` emitters that walk a *merged* tree, i.e. one with an
// upper and a lower half: HTVIterateNode (HTVMode::HTV / LAZY) and ViewIterateNode (HTVMode::NONE).
// Both traverse the same structure and only differ in what they emit per node.
//
// Note on the availability sets: the two emitters used to declare a member called `availableNodes`
// that meant *different* collector modes (FTree::All in the view emitter, FTree::IgnoreLowerRoots in
// the hashtable-view emitter). The shared set is therefore spelled `availableNodesAll` here, and any
// emitter needing another mode declares it under its own, distinct name.
struct MergedIterateNodeGenerator : public FIteratorGenerator {
   FTreeTranslator upper;
   FTreeTranslator lower;
   const FNode* parent = nullptr;

   std::unordered_set<size_t> availableNodesAll; // FTree::All
   std::unordered_set<size_t> availableNodesUpper; // FTree::OnlyUpper
   std::unordered_map<size_t, const FNode*> collectedParents;
   bool isReferencedSubtree = false;
   size_t referenceRoot = 0;

   MergedIterateNodeGenerator(FileWriter& o, const FIterator& iter)
      : FIteratorGenerator(o, iter),
        upper(*iter.getOwner().getTopTree(), "upper"),
        lower(*iter.getOwner().getLowerTree(), "lower"),
        availableNodesAll(iter.getOwner().collectComposedAvailableNodes(FTree::All)),
        availableNodesUpper(iter.getOwner().collectComposedAvailableNodes(FTree::OnlyUpper)) {
   }

   void visit(const FNodeMerged& node) override { generateIterator(node); }
   void visit(const FNodeOwning& node) override { generateIterator(node); }
   void visit(const FNodeReferencing& node) override { generateIterator(node); }
   void visit(const FNodeIndex& node) override { generateIterator(node); }

   virtual void generateIterator(const FNode& node) = 0;

   // Records, for each child of each collected node, which collected node owns it.
   void collectParents(const std::vector<const FNode*>& collectedNodes);
   const FNode& getReferencedNodeParent(const FNode& collectedNode, size_t& idx);
   const FNode& getReferencedNodeParent(const FNode& collectedNode);
};
// ---------------------------------------------------------------------------------------------------
inline void MergedIterateNodeGenerator::collectParents(const std::vector<const FNode*>& collectedNodes) {
   for (const auto* n : collectedNodes) {
      for (auto& child : n->getChildren())
         collectedParents[child->getNodeId()] = n;
   }
}
// ---------------------------------------------------------------------------------------------------
inline const FNode& MergedIterateNodeGenerator::getReferencedNodeParent(const FNode& collectedNode) {
   size_t idx = 0;
   return getReferencedNodeParent(collectedNode, idx);
}
// ---------------------------------------------------------------------------------------------------
inline const FNode& MergedIterateNodeGenerator::getReferencedNodeParent(const FNode& collectedNode, size_t& idx) {
   if (isReferencedSubtree)
      return *parent;
   for (const FNode* colNode : parent->getCollectedNodes()) {
      for (const auto& child : colNode->getChildren()) {
         if (*child == collectedNode) {
            return *colNode;
         }
      }
      idx++;
   }
   assert(false && "should never be reached (parent nodes did not contain the searched node");
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
