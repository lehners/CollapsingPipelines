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
struct AppendEmptyTreeHTV : public FNodeGenerator {
   FTreeTranslator mergedFTreeTranslator;
   FTreeTranslator beforeTreeTranslator;
   FHandle parentHandle{"parentHandle", 0};

   std::unordered_set<size_t> availableNodes;
   std::unordered_set<size_t> availableNodesLazy;

   DeriveBeforeMergeMap::ParentMap node2parent;
   bool isMergingNode = true;
   const FIterator& iterator;
   const FNode* parentNode = nullptr;
   bool doCaching = true;
   bool hasLostComposition = false;
   bool referencedSubtree = false;

   AppendEmptyTreeHTV(FileWriter& o, const FTree& mergedFTree, bool cache)
      : FNodeGenerator(o),
        mergedFTreeTranslator(mergedFTree, "container"),
        beforeTreeTranslator(*mergedFTree.getTopTree()),
        availableNodes(mergedFTree.getTopTree()->collectComposedAvailableNodes(FTree::IgnoreLowerRoots)),
        availableNodesLazy(mergedFTree.getTopTree()->collectComposedAvailableNodes(FTree::LazyNodes)),
        iterator(*mergedFTree.getTopIterator()),
        doCaching(cache) {
      for (auto& reqNodeId : iterator.getRequiredNodeIDs())
         availableNodes.insert(reqNodeId);
      auto res = DeriveBeforeMergeMap::getChildTreesMap(mergedFTree);
      node2parent = std::get<1>(res);
   }

   void visit(const FNodeReferencing& mergedFTreeNode) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeOwning&) override { unreachable(); }
   void visitRoot(const FNodeMerged& node) override;

   void genCode(const FNode& node, bool isRoot);
   void reserveAllocationSize(const FNode& afterInsertTreeNode, bool isRoot);

   void recurseChildren(const FNode& node, const FNode* mergedNode);
};
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::visitRoot(const FNodeMerged& afterInsertTreeNode) {
   auto useLocalStorage = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   auto localReference = useLocalStorage ? fw::fmt(", {}::{}::reference local", mergedFTreeTranslator.classname(), FTreeUtil(afterInsertTreeNode).listType()) : fw::nop();
   if (doCaching)
      out << fw::fmt("auto appendEmptyTreeHTV({} toInsert{}, HandleStorage& hs) {{", FTreeUtil::getQualifiedHashtableViewName(*mergedFTreeTranslator.getFTree().getTopIterator()), std::move(localReference)) << fw::endl()
          << "[[maybe_unused]] size_t size2reserve = 1;" << fw::endl()
          << "bool useCached = true;" << fw::endl()
          << "auto& container = *this;" << fw::endl();
   else
      out << fw::fmt("auto appendEmptyTreeHTV({} toInsert{}) {{", FTreeUtil::getQualifiedHashtableViewName(*mergedFTreeTranslator.getFTree().getTopIterator()), std::move(localReference)) << fw::endl()
          << "[[maybe_unused]] size_t size2reserve = 1;" << fw::endl()
          << "HandleStorage hs;" << fw::endl()
          << "auto& container = *this;" << fw::endl();

   genCode(afterInsertTreeNode, true);
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::visit(const FNodeReferencing& node) {
   if (getHTVModeSetting() == HTVMode::LAZY && (hasLostComposition || availableNodesLazy.contains(node.getNodeId()))) {
      TemporarySetter ts(referencedSubtree, true);
      hasLostComposition = true;
      genCode(node, false);
   } else {
      const FNode* iterNode = nullptr;
      for (auto& col : parentNode->getCollectedNodes()) {
         auto found = std::find_if(col->getChildren().begin(), col->getChildren().end(), [&node](auto& val) { return *val == node; });
         if (found != col->getChildren().end()) {
            iterNode = col;
            break;
         }
      }
      assert(iterNode != nullptr);
      out << fw::fmt("std::get<{}>(*{}).merge({}.get<{}>());", FTreeUtil(*parentNode).getChildIdx(node), parentHandle.gen(), FTreeUtil(*iterNode).iteratorVar(), beforeTreeTranslator.iuEnum(*node.getIUs().front())) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::visit(const FNodeMerged& afterInsertTreeNode) {
   genCode(afterInsertTreeNode, false);
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::recurseChildren(const FNode& node, const FNode* mergedNode) {
   // here we generate the cache check for all nodes in the subtree which are used within the same loop.
   const auto& lowerRoot = mergedFTreeTranslator.getFTree().getLowerTree()->getRootNode();
   for (const auto& child : node.getChildren()) {
      if (child.get() == mergedNode || lowerRoot.containsIU(*child->getIUs().front()))
         continue;
      auto colNodes = child->getCollectedNodes();
      for (const auto* col : colNodes)
         if (availableNodes.contains(col->getNodeId()))
            out << fw::separator() << fw::fmt("hs.iter{0} == toInsert.getiter{0}Ref()", col->getNodeId());
      recurseChildren(*child, mergedNode);
   }
};
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::genCode(const FNode& afterInsertTreeNode, bool isRoot) {
   const auto& lowerRoot = mergedFTreeTranslator.getFTree().getLowerTree()->getRootNode();
   if (doCaching) {
      auto collectedNodes = afterInsertTreeNode.getCollectedNodes();
      out << "useCached &= " << fw::pushSeparator(" && ");
      for (const auto* col : collectedNodes)
         if (availableNodes.contains(col->getNodeId()))
            out << fw::separator() << fw::fmt("hs.iter{0} == toInsert.getiter{0}Ref()", col->getNodeId());

      recurseChildren(afterInsertTreeNode, afterInsertTreeNode.getMergedNode());

      out << fw::popSeparator() << fw::sendl()
          << "if (!useCached) {" << fw::endl();
      for (const auto* col : collectedNodes)
         if (availableNodes.contains(col->getNodeId()))
            out << fw::fmt("hs.iter{0} = toInsert.getiter{0}Ref()", col->getNodeId()) << fw::sendl();
   }
   auto collectedNodes = referencedSubtree ? std::vector<const FNode*>{&afterInsertTreeNode} : afterInsertTreeNode.getCollectedNodes();
   size_t openendLoops = 0;
   FHandle newHandle(parentHandle.val == "parentHandle" || parentHandle.val.starts_with("hs") ? "hs.handle" : "handle", afterInsertTreeNode.getNodeId());
   auto prefix = newHandle.val.starts_with("hs") ? "" : "[[maybe_unused]] auto ";
   for (auto* col : collectedNodes) {
      if (availableNodes.contains(col->getNodeId())) {
         out << fw::fmt("hs.{0} = toInsert.get{0}Ref();", FTreeUtil(*col).iteratorVar()) << fw::endl()
             << fw::fmt("auto {0} = toInsert.get{0}();", FTreeUtil(*col).iteratorVar()) << fw::endl();
      } else if (availableNodesLazy.contains(col->getNodeId())) {
         const auto& parentInfo = node2parent[col->getNodeId()];
         out << fw::fmt("auto {0} = toInsert.begin{1}({2});", FTreeUtil(*col).iteratorVar(), col->getNodeId(), FTreeUtil(*parentInfo.parent).iteratorVar()) << fw::endl();
         newHandle.val = "handle";
         prefix = "[[maybe_unused]] auto ";
      } else {
         // we have to iterate over a node since it is currently not available
         const auto& parentInfo = node2parent[col->getNodeId()];
         out << fw::fmt("for (auto {0} = toInsert.begin{1}({2}); !{0}.isLast(); ++{0}) {{", FTreeUtil(*col).iteratorVar(), col->getNodeId(), FTreeUtil(*parentInfo.parent).iteratorVar()) << fw::endl();
         ++openendLoops;
      }

      for (auto& iu : col->getIUs()) {
         out << fw::fmt("auto& {} = {}.get<{}>();", iu, FTreeUtil(*col).iteratorVar(), beforeTreeTranslator.iuEnum(*iu)) << fw::endl();
      }
   }

   FWContainer localContainer = isRoot && SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get() ? "local" : fw::nop();
   FHandle childHandle;
   out << fw::fmt("{}{} = {}", prefix, newHandle.gen(), mergedFTreeTranslator.push_back(parentHandle, childHandle, afterInsertTreeNode.getIUs(), localContainer)) << fw::endl();
   // out << "[[maybe_unused]]" << mergedFTreeTranslator.push_back(parentHandle, newHandle, afterInsertTreeNode.getIUs(), localContainer) << fw::endl();

   // now generate all unflat children:
   for (const auto& child : afterInsertTreeNode.getChildren()) {
      if (child.get() == afterInsertTreeNode.getMergedNode())
         continue; // the position where we insert sth has to be generated as last because we return this.
      if (lowerRoot.containsIU(*child->getIUs().front()))
         continue; // ignore nodes, which stem from the lower part of the tree.
      assert(!child->getIUs().empty());

      TemporarySetter tsParentNode(parentNode, &afterInsertTreeNode);
      TemporarySetter tsParentHandle(parentHandle, newHandle);
      TemporarySetter tsMergingNode(isMergingNode, false);
      TemporarySetter tsDoCaching(doCaching, false);
      apply(*child);
   }

   //reserveAllocationSize(afterInsertTreeNode, isRoot);
   if (doCaching) {
      out << "}" << fw::endl();
   }

   if (afterInsertTreeNode.getMergedNode() != nullptr) {
      TemporarySetter tsParentNode(parentNode, &afterInsertTreeNode);
      TemporarySetter tsParentHandle(parentHandle, newHandle);
      apply(*afterInsertTreeNode.getMergedNode());
   } else if (isMergingNode) {
      // the node, which does not have a merged child in the path, is the node, where the other tree is inserted
      if (doCaching) {
         out << fw::fmt("return {};", newHandle.gen()) << fw::endl(); // return the handle
      } else {
         out << fw::fmt("return std::make_tuple({}, hs);", newHandle.gen()) << fw::endl(); // return the handle
      }
   }

   for (size_t i = 0; i < openendLoops; ++i) {
      out << fw::fmt("}}") << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void AppendEmptyTreeHTV::reserveAllocationSize(const FNode& afterInsertTreeNode, [[maybe_unused]] bool isRoot) {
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
         out << fw::fmt("size2reserve *= std::get<{}>(*iterator.iter{}).size();", childIdx, parentInfo.parent->getNodeId()) << fw::endl();
      }
      // reserve the size of the node
      out << mergedFTreeTranslator.reserve(parentHandle, *mergedNode->getIUs().front(), "size2reserve") << fw::sendl();
   } else {
      assert(FNodeListTypes::getListType(isRoot, afterInsertTreeNode.needsLock()).first != factDB::infra::list::ListTypeEnum::STLVector);
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
