#pragma once
// ---------------------------------------------------------------------------------------------------
#include "ListTypes.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/newftree/generator/iterator/IteratorVars.hpp"
#include "factDB/newftree/generator/util/DeriveBeforeMergeMap.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct AppendEmptyTree : public FNodeGenerator {
   FTreeTranslator mergedFTreeTranslator;
   FHandle lastHandle;
   DeriveBeforeMergeMap::ParentMap node2parent;
   DeriveBeforeMergeMap::ComposedSet composedNodes;
   bool isMergingNode = true;
   bool doCaching = false;
   bool isComposedSubtree = false;
   const FIterator& iterator;
   std::unordered_set<size_t> lazyAvailableNodes;

   AppendEmptyTree(FileWriter& o, const FTree& mergedFTree, bool caching)
      : FNodeGenerator(o), mergedFTreeTranslator(mergedFTree, "container"), doCaching(caching), iterator(*mergedFTree.getTopIterator()) {
      auto res = DeriveBeforeMergeMap::getChildTreesMap(mergedFTree);
      node2parent = std::get<1>(res);
      composedNodes = std::get<2>(res);
      if (iterator.getOwner().getLowerTree() != nullptr)
         lazyAvailableNodes = iterator.getOwner().collectComposedAvailableNodes(FTree::LazyNodes);
   }

   void visit(const FNodeReferencing& mergedFTreeNode) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeOwning&) override { unreachable(); }
   void visitRoot(const FNodeMerged& node) override;

   void genCode(const FNode& node, bool isRoot);
   void reserveAllocationSize(const FNode& afterInsertTreeNode, bool isRoot);
};
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTree::visitRoot(const FNodeMerged& afterInsertTreeNode) {
   auto useLocalStorage = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   auto localReference = useLocalStorage ? fw::fmt(", {}::{}::reference local", mergedFTreeTranslator.classname(), FTreeUtil(afterInsertTreeNode).listType()) : fw::nop();
   auto handleStorage = doCaching ? ", HandleStorage& hs" : fw::nop();
   out << fw::fmt("auto appendEmptyTree(const {}& iterator{}{}) {{", FTreeUtil::getQualifiedIteratorName(*mergedFTreeTranslator.getFTree().getTopIterator()), std::move(localReference), std::move(handleStorage)) << fw::endl()
       << fw::condition(doCaching, "bool useCached = true;") << fw::endl_non_empty()
       << fw::condition(!doCaching, "HandleStorage hs;") << fw::endl_non_empty()
       << "[[maybe_unused]] size_t size2reserve = 1;" << fw::endl()
       << "auto& container = *this;" << fw::endl();

   genCode(afterInsertTreeNode, true);
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTree::visit(const FNodeReferencing& afterInsertTreeNode) {
   genCode(afterInsertTreeNode, false);
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTree::visit(const FNodeMerged& afterInsertTreeNode) {
   genCode(afterInsertTreeNode, false);
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTree::genCode(const FNode& afterInsertTreeNode, bool isRoot) {
   auto useHTV = getHTVModeSetting();
   auto collectedNodes = afterInsertTreeNode.getCollectedNodes();
   // Only a node the upper iterator holds a cursor for has a cache member in HandleStorage (see
   // IteratorVars, which emits them for the nodes contained in that iterator). A node that is merely fixed
   // inside an index entry has none -- and needs none: it is 1:1 with its parent, so the enclosing
   // `if (!useCached)` already re-pushes it exactly when the parent is re-pushed.
   std::vector<const FNode*> cachedNodes;
   for (const auto* colNode : collectedNodes)
      if (colNode->isRequired(iterator))
         cachedNodes.push_back(colNode);
   const bool emitCaching = doCaching && (!isComposedSubtree || useHTV != HTVMode::LAZY) && !cachedNodes.empty();
   if (emitCaching) {
      out << "useCached &= " << fw::pushSeparator(" && ");
      for (const auto* colNode : cachedNodes)
         out << fw::separator() << fw::fmt("hs.iter{0} == iterator.getiter{0}Ref()", colNode->getNodeId());
      out << fw::popSeparator() << fw::sendl()
          << "if (!useCached) {" << fw::endl();
      for (const auto* colNode : cachedNodes)
         out << fw::fmt("hs.iter{0} = iterator.getiter{0}Ref()", colNode->getNodeId()) << fw::sendl();
   }

   FTreeTranslator beforeInsertTopTranslator(*mergedFTreeTranslator.getFTree().getTopTree());
   FHandle afterHandle("hs.handle", afterInsertTreeNode.getNodeId());
   bool newHandle = false;
   if (useHTV == HTVMode::LAZY && isComposedSubtree && !collectedNodes.empty() && lazyAvailableNodes.contains(collectedNodes.front()->getNodeId())) {
      for (const IU* iu : afterInsertTreeNode.getIUs()) {
         out << fw::fmt("auto& {0} = iterator.get<{1}>().get<{1}>();", iu, beforeInsertTopTranslator.iuEnum(*iu)) << fw::endl();
      }
      afterHandle = FHandle("handle", afterInsertTreeNode.getNodeId());
      newHandle = true;
   } else {
      for (const IU* iu : afterInsertTreeNode.getIUs()) {
         out << fw::fmt("auto& {} = iterator.get<{}>();", iu, beforeInsertTopTranslator.iuEnum(*iu)) << fw::endl();
      }
   }
   FWContainer localContainer = isRoot && SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get() ? "local" : fw::nop();
   FHandle childHandle;
   auto prefix = newHandle ? "[[maybe_unused]] auto " : "";
   out << fw::fmt("{}{} = {}", prefix, afterHandle.gen(), mergedFTreeTranslator.push_back(lastHandle, childHandle, afterInsertTreeNode.getIUs(), localContainer)) << fw::endl();

   TemporarySetter ts(lastHandle, afterHandle);
   const auto& lowerRoot = mergedFTreeTranslator.getFTree().getLowerTree()->getRootNode();
   for (const auto& child : afterInsertTreeNode.getChildren()) {
      if (child.get() == afterInsertTreeNode.getMergedNode())
         continue;
      if (lowerRoot.containsIU(*child->getIUs().front()))
         continue; // ignore nodes, which stem from the lower part of the tree.
      assert(!child->getIUs().empty());

      auto referenceID = child->getCollectedNodes().front()->getNodeId();
      TemporarySetter tsCS(isComposedSubtree, isComposedSubtree || afterInsertTreeNode.getCollectedNodes().front()->getComposed());
      // only a reference has a list in the upper tree to splice: a materialized child owns its list and has
      // to be filled by recursing into it, pushing the values the accessors hand over
      if (child->type == FNode::Reference && ((useHTV != HTVMode::LAZY) || (!lazyAvailableNodes.contains(referenceID) || !isComposedSubtree))) {
         out << fw::fmt("std::get<{}>(*{}).merge(iterator.get<{}>());", FTreeUtil(afterInsertTreeNode).getChildIdx(*child), afterHandle.gen(), beforeInsertTopTranslator.iuEnum(*child->getIUs().front())) << fw::endl();
      } else if (static_cast<const FNodeOwning*>(child.get()) != afterInsertTreeNode.getMergedNode()) {
         TemporarySetter tsMergingNode(isMergingNode, false);
         apply(*child);
      }
   }

   reserveAllocationSize(afterInsertTreeNode, isRoot);
   if (emitCaching)
      out << "}" << fw::endl();

   if (afterInsertTreeNode.getMergedNode() != nullptr) {
      apply(*afterInsertTreeNode.getMergedNode());
   } else if (isMergingNode) {
      // the node, which does not have a merged child in the path, is the node, where the other tree is inserted
      if (doCaching) {
         out << fw::fmt("return {};", afterHandle.gen()) << fw::endl(); // return the handle
      } else {
         out << fw::fmt("return std::make_tuple({}, hs);", afterHandle.gen()) << fw::endl(); // return the handle
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTree::reserveAllocationSize(const FNode& afterInsertTreeNode, [[maybe_unused]] bool isRoot) {
   const auto& mergedNode = afterInsertTreeNode.getMergedNode();
   if (mergedNode != nullptr && !mergedFTreeTranslator.getFTree().getTopTree()->isComposedTree()) { // reserve only if not composed nodes are used
      // if std::vector grows, it may have to relocate. Hence, the iterators are invalidated. Therefore, we want to reserve the child node.
      // but we may want to remove this for deque and other structures, where this is no issue
      out << "size2reserve = 1;" << fw::endl();
      auto collectedNodes = afterInsertTreeNode.getMergedNode()->getCollectedNodes();
      for (const auto* curChild : collectedNodes) { // calc the size to reserve
         assert(node2parent.contains(curChild->getNodeId()));
         const auto& parentInfo = node2parent[curChild->getNodeId()];
         auto childIdx = FTreeUtil(*parentInfo.parent).getChildIdx(parentInfo.childIdx);
         auto parentNodeId = parentInfo.parent->getNodeId();
         if (getHTVModeSetting() != HTVMode::LAZY || !composedNodes.contains(parentNodeId)) {
            // An index-backed parent stores a chain entry, so the source list hangs below the iterator kept
            // in that entry instead of sitting at a tuple index of the element -- the same distinction
            // FTreeUtil::childList makes. Indexing the entry directly runs off the end of its 2-tuple.
            // How far iterator.iter<parent> has to be dereferenced to reach that element in turn depends on
            // the grandparent, since an index-backed grandparent makes it an Iterate<parent> around a cursor.
            const FNode* grandParent = node2parent.contains(parentNodeId) ? node2parent[parentNodeId].parent : nullptr;
            auto element = FTreeUtil(*parentInfo.parent).elementOf(grandParent, fw::fmt("iterator.iter{}", parentNodeId));
            if (parentInfo.parent->getIndexIterator() != nullptr)
               out << fw::fmt("size2reserve *= std::get<1>({}).get<{}>().size();", std::move(element), FTreeTranslator(iterator.getOwner()).iuEnum(*curChild->getIUs().front())) << fw::endl();
            else
               out << fw::fmt("size2reserve *= std::get<{}>({}).size();", childIdx, std::move(element)) << fw::endl();
         }
      }
      // reserve the size of the node
      out << mergedFTreeTranslator.reserve(lastHandle, *mergedNode->getIUs().front(), "size2reserve") << fw::sendl();
   } else {
      assert(FNodeListTypes::getListType(isRoot, afterInsertTreeNode.needsLock()).first != factDB::infra::list::ListTypeEnum::STLVector);
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
