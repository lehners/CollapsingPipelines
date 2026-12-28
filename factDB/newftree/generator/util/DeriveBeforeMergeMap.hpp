#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct DeriveBeforeMergeMap : public FNodeGenerator {
   struct ParentInfo {
      const FNode* parent;
      size_t childIdx;
   };
   struct NodeInfo {
      const FTree& tree;
      const FNode& node;
   };

   using IUMap = std::unordered_map<const IU*, NodeInfo, IUPointerHash, IUPointerEqual>;
   using ParentMap = std::unordered_map<size_t, ParentInfo>; // map  a node the index of is parent and the index in this node.
   using ComposedSet = std::unordered_set<size_t>; // set with all composed nodes

   private:
   ParentMap node2parent;
   IUMap iu2node;
   ComposedSet composed_set;

   const FTree& curTree;

   DeriveBeforeMergeMap(const FTree& tree) : FNodeGenerator(fw::nullStream), curTree(tree) {}

   void visitRoot(const FNodeMerged& node) override { genCode(node.getOwningNode()); }
   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node rather than letting the base forward to its owning node: callers ask the recorded
   // parent whether it is index-backed, and the owning node always answers no
   void visit(const FNodeIndex& node) override { genCode(node); }
   void genCode(const FNode& node);
   void mergeMaps(const DeriveBeforeMergeMap& other);

   public:
   static std::tuple<IUMap, ParentMap, ComposedSet> getChildTreesMap(const FTree& tree);
};
// ---------------------------------------------------------------------------------------------------
inline void DeriveBeforeMergeMap::genCode(const FNode& node) {
   for (auto* iu : node.getIUs())
      iu2node.emplace(iu, NodeInfo{curTree, node});
   size_t idx = 0;
   for (const auto& child : node.getChildren()) {
      if (composed_set.contains(node.getNodeId()) || child->getComposed() != nullptr)
         composed_set.insert(child->getNodeId());
      node2parent[child->getNodeId()] = {&node, idx};
      idx++;
   }
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void DeriveBeforeMergeMap::mergeMaps(const DeriveBeforeMergeMap& other) {
   iu2node.insert(other.iu2node.begin(), other.iu2node.end());
   node2parent.insert(other.node2parent.begin(), other.node2parent.end());
   composed_set.insert(other.composed_set.begin(), other.composed_set.end());
}
// ---------------------------------------------------------------------------------------------------
inline std::tuple<DeriveBeforeMergeMap::IUMap, DeriveBeforeMergeMap::ParentMap, DeriveBeforeMergeMap::ComposedSet> DeriveBeforeMergeMap::getChildTreesMap(const FTree& tree) {
   DeriveBeforeMergeMap d1(*tree.getTopTree());
   d1.apply(tree.getTopTree()->getRootNode());

   DeriveBeforeMergeMap d2(*tree.getLowerTree());
   d2.apply(tree.getLowerTree()->getRootNode());

   d1.mergeMaps(d2);

   return {d1.iu2node, d1.node2parent, d1.composed_set};
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB