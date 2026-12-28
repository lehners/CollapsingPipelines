#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVIteratedTupleSize : public FIteratorGenerator {
   private:
   std::unordered_set<size_t> consideredNodes;
   FWContainer previousSizeVar = "unspecified";
   std::unordered_set<size_t> generatedIterators;
   std::unordered_set<size_t> availableNodes;

   protected:
   using TemporarySetterVector = std::vector<std::unique_ptr<TemporarySetterBase>>;

   FWContainer currentList = "unspecified";
   const FNode* parent = nullptr;

   public:
   HTVIteratedTupleSize(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter), availableNodes(iterator.getOwner().collectComposedAvailableNodes(FTree::All)) {};

   void visitRoot(const FNodeMerged& node) override;
   void visit(const FNodeOwning& node) override { visitAll(node); }
   void visit(const FNodeIndex& node) override { visitAll(node); }
   void visit(const FNodeReferencing& node) override { visitAll(node); }
   void visit(const FNodeMerged& node) override { visitAll(node); }
   void visitAll(const FNode& node);
   /// Whether the merging iterator this node delegates to fixes it. Such a node is emitted over there as a
   /// PseudoListIterator, which deliberately has neither isLast() nor operator++ -- so the counting loop
   /// cannot be built around it, and should not be: a fixed node contributes exactly one tuple.
   /// Follows the whole delegation chain, not just one merge step: Iterate<N> here is a ReferenceIterator
   /// into the lower merging iterator, which for a node inside an index-backed subtree is itself another
   /// ReferenceIterator, and so on until some earlier tree owns the node outright.
   bool isFixedInMergingIterator(const FNode& node) const {
      std::vector<const FTree*> todo;
      std::unordered_set<const FTree*> seen;
      const FTree& owner = iterator.getOwner();
      todo.push_back(owner.getTopTree());
      todo.push_back(owner.getLowerTree());
      while (!todo.empty()) {
         const FTree* tree = todo.back();
         todo.pop_back();
         if (tree == nullptr || !seen.insert(tree).second)
            continue;
         const FIterator* mergingIterator = tree->getMergingIterator();
         if (mergingIterator != nullptr && node.isRequired(*mergingIterator))
            return true;
         if (tree->wasMerged()) {
            todo.push_back(tree->getTopTree());
            todo.push_back(tree->getLowerTree());
         }
      }
      return false;
   }
   /// Iterate the node itself and descend into its children, so every descendant contributes through the
   /// iteration generated for it. The ordinary shape -- index-backed nodes use it too, rather than asking
   /// the accessor for a size it may not be able to give.
   void emitCountingLoop(const FNode& node, FWContainer& vSize, FWContainer& vSum);

   TemporarySetterVector start_cache_code(const FNodeOwning& child);
   void end_cache_code(const FNodeOwning& node, TemporarySetterVector& tmpSetter);
};
// ---------------------------------------------------------------------------------------------------
inline void HTVIteratedTupleSize::visitRoot(const FNodeMerged& rootNode) {
   IUSet allRequiredIUs = iterator.getIteratedIUs();
   auto availableIUs = iterator.getOwner().collectComposedAvailableIUs(FTree::IgnoreLowerRoots);
   auto upperAllIUs = iterator.getOwner().getTopTree()->collectIUs();
   auto differenceUpper = allRequiredIUs.intersect(upperAllIUs).difference(availableIUs);

   auto lowerAllIUs = iterator.getOwner().getLowerTree()->collectIUs();
   auto differenceLower = allRequiredIUs.intersect(lowerAllIUs).difference(availableIUs);
   auto flatNodes = iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots);
   auto requiredNodes = iterator.getRequiredNodeIDs();
   for (auto& r : requiredNodes)
      flatNodes.insert(r);

   auto generateFunction = [&](const IUSet& difference, bool upper, const std::string& tree, const std::unordered_set<size_t>& allNodes, const FNodeOwning& node) {
      if (!upper && !iterator.getRequiredNodeIDs().contains(node.getNodeId())) {
         auto useHTVCache = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get();
         // in this case we can do a shortcut: iterate over the HT and calc the size for each match
         out << fw::fmt("size_t iteratedTupleSize_lower(bool useCache) const {{") << fw::endl()
             << fw::fmt("  auto iterator = *this;") << fw::endl()
             << fw::fmt("  size_t size = 0;") << fw::endl()
             << fw::fmt("  [[maybe_unused]] auto first = iterator.lower;") << fw::endl()
             << fw::condition(useHTVCache, "if (std::get<0>(iterator.lower->val) == 0) {") << fw::endl_non_empty()
             << fw::fmt("  for (Iterate{0} chainIter = iterator.begin{0}(); !chainIter.isLast(); ++chainIter) {{", node.getNodeId()) << fw::endl()
             << fw::fmt("    size += {}(iterator.lower->val).iteratedTupleSize(useCache);", useHTVCache ? "std::get<1>" : "") << fw::endl()
             << fw::fmt("  }}") << fw::endl()
             << fw::condition(useHTVCache, "  std::get<0>(first->val)  = size;") << fw::endl_non_empty()
             << fw::condition(useHTVCache, "} else {") << fw::endl_non_empty()
             << fw::condition(useHTVCache, "  size = std::get<0>(iterator.lower->val);") << fw::endl_non_empty()
             << fw::condition(useHTVCache, "}") << fw::endl_non_empty()
             << fw::fmt("  return size;") << fw::endl()
             << fw::fmt("}}") << fw::endl();
         return;
      } else if (difference.empty()) {
         out << fw::fmt("size_t iteratedTupleSize_{}(bool useCache) const {{ return {}.iteratedTupleSize(useCache); }}", upper ? "upper" : "lower", tree) << fw::endl();
         return;
      }
      // is the case, where the lower tree is partially iterated properly handled?
      // yes, because then the HT chain has to be iterated

      // first get all nodes which the counter actually considers
      consideredNodes.clear();
      for (auto& n : allNodes) {
         if (!flatNodes.contains(n))
            consideredNodes.insert(n);
      }

      // assert(!consideredNodes.contains(iterator.getOwner().getRootNode().getNodeId()));

      FWContainer vSize = fw::fmt("size{}", node.getNodeId());
      FWContainer vSum = fw::fmt("totalSize");

      out << fw::fmt("size_t iteratedTupleSize_{}([[maybe_unused]] bool useCache=true) const {{", upper ? "upper" : "lower") << fw::endl()
          << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
          << fw::fmt("size_t {} = 1;", vSize) << fw::endl();
      if (consideredNodes.contains(node.getNodeId())) {
         out << fw::fmt("for (auto {0} = begin{1}(); !{0}.isLast(); ++{0}) {{", FTreeUtil(node).iteratorVar(), node.getNodeId()) << fw::endl();
      }
      TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);

      TemporarySetter<const FNode*> tsParent(parent, &node); // cheat to have a parent here
      // auto curLastVarTmp = start_cache_code(node);
      for (auto& child : node.getChildren()) {
         TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar().dereference().dereference()));
         apply(*child);
      }
      // end_cache_code(node, curLastVarTmp);
      out << fw::fmt("{} += {};", vSum, vSize) << fw::endl();
      if (consideredNodes.contains(node.getNodeId())) {
         out << "}" << fw::endl();
      }
      out << fw::fmt("return {};", vSum) << fw::endl()
          << "}" << fw::endl();
   };

   // we can assume that not iterated parts stay the same since they are not touched by the previous operators and hence the structure is not changed.
   // however, in the subsequent nodes they may change. This simplifies the logic at some points because the before node IDs are equal to the current ones.
   generateFunction(differenceUpper, true, "upper", iterator.getOwner().collectUpperTreeNodes(), rootNode.getOwningNode());
   auto lowerTree = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get() ? "std::get<1>(lower->val)" : "lower->val";
   generateFunction(differenceLower, false, lowerTree, iterator.getOwner().collectLowerTreeNodes(), iterator.getOwner().getInsertedNode()->getOwningNode());

   out << fw::fmt("size_t iteratedTupleSize(bool cache) const {{ return iteratedTupleSize_upper(false) * iteratedTupleSize_lower(cache); }}") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline HTVIteratedTupleSize::TemporarySetterVector HTVIteratedTupleSize::start_cache_code(const FNodeOwning& child) {
   assert(parent != nullptr);
   bool doCacheSetting = SettingBase::getSetting<bool>("codegen.cacheCountStar")->get();
   bool doCache = doCacheSetting && consideredNodes.contains(child.getNodeId());
   auto currentSizeVar = fw::fmt("size{}PL", parent->getNodeId());
   TemporarySetterVector vec;
   if (doCache) {
      // leaf of the current iterator => cache the result for speedup in other steps
      out << fw::fmt("if (useCache && std::get<{}>(*{}) != 0) {{", FTreeUtil::getSizeIdx(), FTreeUtil(*parent).iteratorVar()) << fw::endl()
          << fw::fmt("  {} *= std::get<{}>(*{});", previousSizeVar, FTreeUtil::getSizeIdx(), FTreeUtil(*parent).iteratorVar()) << fw::endl()
          << fw::fmt("}} else {{") << fw::endl()
          << fw::fmt("  size_t {} = 1;", currentSizeVar) << fw::endl();
      vec.push_back(TemporarySetterBase::create(previousSizeVar, std::move(currentSizeVar)));
   }
   return vec;
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIteratedTupleSize::end_cache_code(const FNodeOwning& node, TemporarySetterVector& tmpSetter) {
   if (!tmpSetter.empty()) { // now cache the result, maybe we can use it later
      tmpSetter.clear(); // undo the temporary setting
      auto currentSizeVar = fw::fmt("size{}PL", node.getNodeId());
      out << fw::fmt("if (useCache) std::get<{}>(*{}) = {};", FTreeUtil::getSizeIdx(), FTreeUtil(*parent).iteratorVar(), currentSizeVar) << fw::endl()
          << fw::fmt("{} *= {};", previousSizeVar, currentSizeVar) << fw::endl()
          << "}" << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIteratedTupleSize::visitAll(const FNode& node) {
   FWContainer vSize = fw::fmt("size{}", node.getNodeId());
   FWContainer vSum = fw::fmt("sum{}", node.getNodeId());

   if (!consideredNodes.contains(node.getNodeId()) || isFixedInMergingIterator(node)) { // these are the fixed nodes, we do not want to iterate over these nodes.
      for (auto& child : node.getChildren()) {
         TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar().dereference().dereference()));
         TemporarySetter tsParent(parent, &node);
         apply(*child);
      }
   } else { // iterate over these nodes
      assert(!isNodeRequired(node) || !isNodeRequiredByReferenceIterator(node));
      if (!consideredNodes.contains(parent->getNodeId()) && !generatedIterators.contains(parent->getNodeId())) {
         out << fw::fmt("auto {0} = get{0}();", FTreeUtil(*parent).iteratorVar()) << fw::endl();
         generatedIterators.insert(parent->getNodeId());
      }
      auto parentAccessor = [&]() { return fw::fmt("{}.get<{}>()", FTreeUtil(*parent).iteratorVar(), FTreeTranslator(iterator.getOwner()).iuEnum(*node.getIUs().front())); };
      // An index-backed node that is not this view's lower root is reached through the chain list itself
      // (see HTVIterateNode::generateGetReferencedChild), so walk the chain and ask each stored iterator.
      // Its size() -- the number of chain entries -- would only count tuples for a single node tree.
      const FNode* insertedNode = iterator.getOwner().getInsertedNode();
      const bool readsChainList = node.getIndexIterator() != nullptr && (insertedNode == nullptr || !(node == *insertedNode));
      if (readsChainList && !availableNodes.contains(node.getNodeId())) {
         emitCountingLoop(node, vSize, vSum);
      } else if (node.referencesIndexNode() && !availableNodes.contains(node.getNodeId())) {
         // No iteratedTupleSize() here: depending on how the node's accessor was emitted further back it may
         // yield the chain list rather than the stored iterator. Iterating the node and descending into its
         // children does not care which, and the descendants bring their own sizes.
         emitCountingLoop(node, vSize, vSum);
      } else if (node.isLeaf() && !availableNodes.contains(node.getNodeId())) {
         out << fw::fmt("{} *= {}.size();", previousSizeVar, currentList) << fw::endl();
      } else {
         emitCountingLoop(node, vSize, vSum);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIteratedTupleSize::emitCountingLoop(const FNode& node, FWContainer& vSize, FWContainer& vSum) {
   out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
       << fw::fmt("for (auto {0} = begin{1}({2}); !{0}.isLast(); ++{0}) {{", FTreeUtil(node).iteratorVar(), node.getNodeId(), FTreeUtil(*parent).iteratorVar()) << fw::endl()
       << fw::fmt("  size_t {} = 1;", vSize) << fw::endl();
   for (auto& child : node.getChildren()) {
      TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar().dereference().dereference()));
      TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);
      TemporarySetter tsParent(parent, &node);
      apply(*child);
   }
   out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl()
       << fw::fmt("}}") << fw::endl()
       << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
