#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct FNodeListTypes : public FNodeGenerator {
   const FIterator* composedIterator = nullptr;
   const FTree& tree;
   const std::unordered_set<size_t> upperTreeNodes;
   std::unordered_set<size_t> lostComposition;
   std::unordered_set<size_t> availableNodesLazy;
   std::unordered_set<size_t> availableNodesLazyUpper;
   bool isReferencedSubtree = false;
   bool hasLostComposition = false;
   explicit FNodeListTypes(FileWriter& o, const FTree& tree_)
      : FNodeGenerator(o),
        tree(tree_),
        upperTreeNodes(tree.collectUpperTreeNodes()),
        lostComposition(tree.collectLostCompositionNodes()),
        availableNodesLazy(tree.collectComposedAvailableNodes(FTree::LazyNodes)),
        availableNodesLazyUpper(tree.wasMerged() ? tree.getTopTree()->collectComposedAvailableNodes(FTree::LazyNodes) : std::unordered_set<size_t>{}) {
   }

   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeOwning& node) override;
   void visit(const FNodeIndex& node) override;
   void visit(const FNodeMerged& node) override;
   void visitRoot(const FNodeMerged& node) override;

   static std::pair<infra::list::ListTypeEnum, bool> getListType(bool isRoot, bool needsLock);

   private:
   void genTypeString(const FNode& node, bool owning, bool isRoot);
   std::string getListClass(bool isRoot, bool needsLock, bool owning);
};
// ---------------------------------------------------------------------------------------------------
inline std::pair<infra::list::ListTypeEnum, bool> FNodeListTypes::getListType(bool isRoot, bool needsLock) {
   auto tlsBase = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   auto usePool = SettingBase::getSetting<bool>("codegen.threadPool")->get();
   auto listType = SettingBase::getSetting<infra::list::ListTypeEnum>("codegen.factorized.listType")->get();

   if (isRoot && tlsBase) {
      if (usePool) {
         listType = infra::list::ListTypeEnum::TLFastDequeList;
      } else {
         listType = infra::list::ListTypeEnum::TbbTLFastDequeList;
      }
   }
   switch (listType) {
      case infra::list::ListTypeEnum::STLVector:
      case infra::list::ListTypeEnum::STLDeque:
         assert(infra::list::hasLock(listType));
         return std::make_pair(listType, needsLock);
      case infra::list::ListTypeEnum::FastDequeEnum:
         assert(infra::list::hasLock(listType));
         if (SettingBase::getSetting<bool>("codegen.factorized.inline")->get()) {
            return std::make_pair(infra::list::ListTypeEnum::FastDequeEnumInlining, needsLock);
         } else {
            return std::make_pair(infra::list::ListTypeEnum::FastDequeEnum, needsLock);
         }
      case infra::list::ListTypeEnum::Auto:
         if (needsLock) {
            return std::make_pair(infra::list::ListTypeEnum::TbbConcurrentVector, false);
         } else if (SettingBase::getSetting<bool>("codegen.factorized.inline")->get()) {
            return std::make_pair(infra::list::ListTypeEnum::FastDequeEnumInlining, false);
         } else {
            return std::make_pair(infra::list::ListTypeEnum::FastDequeEnum, false);
         }
      default:
         assert(!infra::list::hasLock(listType));
         return std::make_pair(listType, false);
   }
}
// ---------------------------------------------------------------------------------------------------
/// Whether bottom inserts share their lower list per join key (codegen.factorized.shareBottomInsertLists). Only a
/// FastDeque has the owning-or-referencing variant a shared list needs (HybridFastDeque); any other list type for a
/// bottom insert's locked list keeps one list per element. The layout and the pipeline both ask this, so they agree.
inline bool sharesBottomInsertLists() {
   if (!SettingBase::getSetting<bool>("codegen.factorized.shareBottomInsertLists")->get())
      return false;
   auto type = FNodeListTypes::getListType(false, true).first;
   return type == infra::list::ListTypeEnum::FastDequeEnum || type == infra::list::ListTypeEnum::FastDequeEnumInlining;
}
// ---------------------------------------------------------------------------------------------------
inline std::string FNodeListTypes::getListClass(bool isRoot, bool needsLock, bool owning) {
   auto [listType, needLockReally] = getListType(isRoot, needsLock);
   return infra::list::toClassName(listType, owning) + (needLockReally && owning && !infra::list::hasBuiltInLock(listType) ? "Lockable" : "");
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::genTypeString(const FNode& node, bool owning, bool isRoot) {
   auto useHTV = getHTVModeSetting();

   TemporarySetter tshLC(hasLostComposition,
                         (hasLostComposition && tree.getInsertedNode()->getNodeId() != node.getNodeId()) ||
                            (node.type == FNode::Reference && (availableNodesLazyUpper.contains(node.getCollectedNodes().front()->getNodeId()) || availableNodesLazy.contains(node.getNodeId()) || lostComposition.contains(node.getNodeId()))));
   {
      TemporarySetter tsRS(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
      auto getComposed = [&]() {
         if (node.getIndexIterator() != nullptr)
            return node.getIndexIterator();
         else if (node.getComposed() != nullptr)
            return node.getComposed();
         else
            return composedIterator;
      };
      TemporarySetter tsCI2(composedIterator, getComposed());
      recurseChildren(node);
   }

   bool sizePerList = factDB::SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get();

   assert(!node.getIUs().empty());

   auto sizeContainer = fw::condition(sizePerList, "size_t /*iterated subtree size*/, ");
   auto iuTypes = fw::lc(FTreeUtil(node).genTypes(), fw::separator(!node.getChildren().empty()));
   auto childContainer = fw::iter(node.getChildren() | std::views::transform([](const auto& child) { return FTreeUtil(*child).listType(); }));

   if (useHTV == HTVMode::LAZY && composedIterator != nullptr) {
      // the node lives inside the hashtable view materialized by an ancestor, so it has to be typed against
      // exactly that view. Deriving it from getTopTree()/getLowerTree() instead would always name the view of
      // the previous merge step, which is the wrong one as soon as the ancestor's view stems from further back.
      // assert(composedIterator->getOwner().isComposedTree());
      auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, node);
      out << fw::fmt("using {} = /*{}*/ IteratorWrapper<{}::Iterate{}>;", FTreeUtil(node).listType(), node.getIUs().front(), FTreeUtil::getQualifiedIterationType(*composedIterator), referenceID) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && node.getIndexIterator() != nullptr) {
      // an index node -- or a reference to one, which stores a copy of the very same chain
      const auto& indexIterator = *node.getIndexIterator();
      auto genTypeTuple = algebra::HashTableTranslator::genTypeTuple(indexIterator.getIteratedIUs());
      FWContainer valueType = FTreeUtil::getQualifiedIteratorName(indexIterator);
      if (SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get())
         valueType = fw::lc("std::tuple<size_t, ", std::move(valueType), ">");
      algebra::HashTableTranslator htTranslator("hashtable", std::move(genTypeTuple), valueType);
      // per node: a tree can hold several index-backed nodes, each with its own hashtable
      out << fw::fmt("using {} = {};", FTreeUtil(node).hashtableType(), htTranslator.classname()) << fw::endl()
          << fw::fmt("using {} = /*{}*/ ChainList<{}>;", FTreeUtil(node).listType(), node.getIUs().front(), FTreeUtil(node).hashtableType()) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
      // This node's subtree was materialized as a hashtable view by an earlier step, so the list holds that
      // view -- preceded by the cached subtree size insertAsChildHTVLazy seeds with 0 -- instead of this
      // node's IUs and child lists, which all live inside the view. Everything that reads the list back
      // already assumes that shape: insertAsChildHTVLazy emplaces (0, view), Size.hpp takes
      // iteratedTupleSize() off std::get<1>, and Iterate<N>::get/refCursor go through std::get<1> too.
      out << fw::fmt("using {} = /*{}*/ {}<std::tuple<size_t /*iterated subtree size*/, {}>>;", FTreeUtil(node).listType(), node.getIUs().front(), getListClass(isRoot, node.needsLock(), owning), FTreeUtil::getQualifiedHashtableViewName(*node.getComposed())) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && hasLostComposition) {
      out << fw::fmt("using {} = /*{}*/ {}<std::tuple<{}{}{}>>;", FTreeUtil(node).listType(), node.getIUs().front(), getListClass(isRoot, node.needsLock(), true), sizeContainer, iuTypes, childContainer) << fw::endl();
   } else if (useHTV != HTVMode::LAZY || !isReferencedSubtree) {
      out << fw::fmt("using {} = /*{}*/ {}<std::tuple<{}{}{}>>;", FTreeUtil(node).listType(), node.getIUs().front(), getListClass(isRoot, node.needsLock(), owning), sizeContainer, iuTypes, childContainer) << fw::endl();
   } else {
      auto beforeTree = upperTreeNodes.contains(node.getNodeId()) ? tree.getTopTree() : tree.getLowerTree();
      out << fw::fmt("using {} = /*{}*/ {}::{};", FTreeUtil(node).listType(), node.getIUs().front(), FTreeTranslator(*beforeTree).classname(), FTreeUtil(node).listType()) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::visitRoot(const FNodeMerged& node) {
   genTypeString(node, true, true);
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::visit(const FNodeOwning& node) {
   genTypeString(node, true, false);
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::visit(const FNodeMerged& node) {
   genTypeString(node, true, false);
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::visit(const FNodeReferencing& node) {
   genTypeString(node, false, false);
}
// ---------------------------------------------------------------------------------------------------
inline void FNodeListTypes::visit(const FNodeIndex& node) {
   genTypeString(node, false, false);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
