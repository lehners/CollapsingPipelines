#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/IUSet.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FIterator.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <ranges>
#include <unordered_set>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
namespace algebra {
class HashTableTranslator;
} // namespace algebra
// ---------------------------------------------------------------------------------------------------
struct FHandle {
   std::string val;
   size_t id;
   explicit FHandle(std::string v = {}) : val(std::move(v)) {}
   explicit FHandle(std::string v, size_t idx) : val(std::move(v)), id(idx) {}
   [[nodiscard]] bool isEmpty() const { return val.empty(); }
   [[nodiscard]] fw::FWContainer gen() const { return fw::fmt("{}{}", val, id); }
   void clear() { val = {}; }
   void setUniqueID();

   static void resetCounters();
};
// ---------------------------------------------------------------------------------------------------
struct FTreeUtil {
   const FNode& node;

   explicit FTreeUtil(const FNode& nodeP) : node(nodeP) {}

   inline FWContainer listType() const { return "ListType" + std::to_string(node.getNodeId()); }
   inline FWContainer iteratorType() const { return "ListType" + std::to_string(node.getNodeId()) + "::Iterator"; }
   /// the hashtable an index-backed node chains into -- per node, a tree can hold more than one
   inline FWContainer hashtableType() const { return "HashtableType" + std::to_string(node.getNodeId()); }

   inline FWContainer elementType() const { return fw::fmt("{}::ElementType", listType()); }
   inline FWContainer iteratorVar() { return fw::fmt("iter{}", node.getNodeId()); }

   static inline FWContainer getIteratorName(const FIterator& iterator) { return fw::fmt("FactorizedIterator{}", iterator.getIteratorID()); }
   static inline FWContainer getHashtableViewName(const FIterator& iterator) { return fw::fmt("FactorizedHashtableView{}", iterator.getIteratorID()); }
   static FWContainer getQualifiedIteratorName(const FIterator& iterator);
   static FWContainer getQualifiedHashtableViewName(const FIterator& iterator);
   static FWContainer getQualifiedIterationType(const FIterator& iterator);
   /// Whether the TopInsert hashtable filled by the build-side iterator `build` stores `std::tuple<size_t, Iterator>`
   /// rather than the bare iterator. The old generator keeps its chain-head size memo in slot 0 of every hashtable
   /// (codegen.factorized.useHTVCache). The new generator reads slot 0 only through a ChainList over the hashtable (the
   /// count caches, LAZY only), so it gives the slot exactly to the hashtables setSizeSlotBuilds names for the query.
   static bool hashtableValueHasSizeSlot(const FIterator& build);
   /// New generator: the build-side iterators of the current query whose hashtable has the size slot, decided once all
   /// of the query's trees are lowered (CodegenFactorized::open), before anything that spells a hashtable is emitted.
   static void setSizeSlotBuilds(std::unordered_set<const FIterator*> builds);
   /// New generator: whether the TopInsert hashtable filled by `build` stores its pinned instance, `PinnedIterator<N>`
   /// (cursors reduced to element pointers, templates/NodeCursor.hpp's PinnedCursor) instead of the iterator itself:
   /// where the build tree emits one (gen::hasPinnedIterators). Decided per query by gen::pinnedBuilds.
   static bool hashtableValueIsPinned(const FIterator& build);
   static void setPinnedBuilds(std::unordered_set<const FIterator*> builds);
   /// The iterator type a TopInsert hashtable over `build` stores: `<tree>::PinnedIterator<N>` or `<tree>::FactorizedIterator<N>`.
   static FWContainer getQualifiedStoredIteratorName(const FIterator& build);
   // The id under which the composed hashtable view `composed` declares its Iterate{id}/begin{id}/relink{id}
   // members for `node`. Resolved via the pivot IU, since node ids are only comparable within one tree:
   // getCollectedNodes() only reaches one merge step back, which breaks as soon as the view stems from further back.
   static size_t getComposedNodeId(const FIterator& composed, const FNode& node);

   FWContainer genParamList();
   FWContainer genTypes(bool references = false);

   static size_t getSizeIdx();
   size_t getIUIdx(const IU& iu) const;
   size_t getChildIdx(const FNode& child) const;
   size_t getChildIdx(size_t childIdx) const;

   /// Expression for the list holding `child` inside the dereferenced element `parentExpr` of this node.
   /// An index-backed node stores no child lists of its own -- they hang below the iterator kept in the
   /// chain entry, so the child has to be reached through that iterator's accessor.
   FWContainer childList(const FTree& tree, const FNode& child, FWContainer parentExpr) const;
   /// The same list, turned into a cursor ready to be assigned to `child`'s iterator variable.
   FWContainer childCursor(const FTree& tree, const FNode& child, FWContainer parentExpr) const;
   /// `listExpr.begin()` for this node, named explicitly when `parent` is index-backed: below such a node
   /// this node's iterator is a wrapper whose constructors are all explicit, so an assignment from the bare
   /// chain cursor would not convert. Constructing it directly (member-init lists) does not need this.
   FWContainer beginFrom(const FNode* parent, FWContainer listExpr) const;
   /// The element `iterExpr` points at. Below an index-backed parent this node's iterator is a wrapper
   /// whose operator* yields the chain cursor, so reaching the element takes one more dereference.
   FWContainer elementOf(const FNode* parent, FWContainer iterExpr) const;
};
// ---------------------------------------------------------------------------------------------------
struct FIteratorTranslator;
// ---------------------------------------------------------------------------------------------------
struct FTreeTranslator {
   const FTree& tree_;
   FWContainer name_;
   explicit FTreeTranslator(const FTree& treeP, FWContainer nameP = fw::nop()) : tree_(treeP), name_(std::move(nameP)) {}

   const FNode* getIUOwner(const IU& pivot);
   const FTree& getFTree() const { return tree_; }

   inline FWContainer classname() const { return fw::fmt("FactorizedTable{}", tree_.getRootNode().getNodeId()); }
   inline FWContainer reference() const { return fw::fmt("FactorizedTable{}&", tree_.getRootNode().getNodeId()); }
   FWContainer iuEnum(const IU& iu) const { return fw::fmt("{}::{}", classname(), iu); }

   FWContainer instance() const { return fw::fmt("{} {}", classname(), name_); }
   FWContainer genBegin(const FIterator& iter) const { return fw::fmt("{}.begin{}()", name_, iter.getIteratorID()); }
   FWContainer name() const { return fw::lc(name_); }
   FWContainer size() const { return fw::fmt("{}.size()", name_); }
   FWContainer reserve(const FHandle& handle, const IU& pivot, const FWContainer& size);

   FWContainer push_back(const FHandle& parentHandle, FHandle& childHandle, const IU& pivot, std::initializer_list<FWContainer>&& values, const FWContainer& tlsLocal = {});
   FWContainer push_back(const FHandle& parentHandle, FHandle& childHandle, const OrderedIUSet& iuSet, const FWContainer& tlsLocal = {});
   FWContainer push_back(FHandle& childHandle, const IU& pivot, std::initializer_list<FWContainer>&& values, const FWContainer& tlsLocal = {}) { return push_back(FHandle{}, childHandle, pivot, std::forward<std::initializer_list<FWContainer>>(values), tlsLocal); }
   FWContainer push_back(FHandle& childHandle, const OrderedIUSet& values, const FWContainer& tlsLocal = {}) { return push_back(FHandle{}, childHandle, values, tlsLocal); }

   FWContainer getInsertHandleType() const;
   FWContainer handleStorage() const { return fw::fmt("hs{}", tree_.getRootNode().getNodeId()); }
   FWContainer genHandleStorage() const { return fw::fmt("{}::HandleStorage {};", classname(), handleStorage()); }
   FWContainer insertHandleStorage() const { return fw::fmt("ihs{}", tree_.getRootNode().getNodeId()); }
   FWContainer genInsertHandleStorage() const { return fw::fmt("{}::InsertHandleStorage {};", classname(), insertHandleStorage()); }
   FWContainer getIteratorRef(const FNode* node) const { return fw::fmt("{}.get{}Ref()", name(), FTreeUtil(*node).iteratorVar()); }
   FWContainer constructMergingIterator(FIteratorTranslator& mergingIterator) const;
   FWContainer constructHashtableView(const algebra::HashTableTranslator& ht, const FWContainer& htIter) const;
   FWContainer constructHashtableView(const algebra::HashTableTranslator& ht, const FWContainer& htIter, const FIteratorTranslator& iterator) const;
   FWContainer insertAsChild(const FHandle& handle, bool useInsertHandleStorage = true, bool cachedHTV = false);
   FWContainer appendEmptyTree(const FHandle& handle, const FWContainer& tlsLocal, bool useHandleStorage = true);
   FWContainer hashtableViewIter() const;

   FIteratorTranslator getIteratorTranslator(const FIterator& iterator, FWContainer instanceName = fw::nop()) const;
   FIteratorTranslator getFrontIteratorTranslator(FWContainer instanceName = fw::nop()) const;
   FIteratorTranslator getMergingIteratorTranslator(FWContainer instanceName = fw::nop()) const;
   FIteratorTranslator getTopIteratorTranslator(FWContainer instanceName = fw::nop()) const;
   FIteratorTranslator getLowerIteratorTranslator(FWContainer instanceName = fw::nop()) const;
   auto& getIterators() const { return tree_.getIterators(); }
   auto isComposedTree() const { return tree_.isComposedTree(); }
   bool hasInsertIndexNode() const { return tree_.wasMerged() ? tree_.getInsertedNode()->type == FNode::Index : false; }

   bool hasComposedSubiterator() const;
};
// ---------------------------------------------------------------------------------------------------
struct FIteratorTranslator {
   const FIterator& iterator;
   /// the name of this instance
   FWContainer instanceName;
   FWContainer ftreeName;

   FWContainer name() { return instanceName; }
   FIteratorTranslator(const FTreeTranslator& ownerTranslatorP, const FIterator& iteratorP, FWContainer instanceNameP) : iterator(iteratorP), instanceName(std::move(instanceNameP)), ftreeName(ownerTranslatorP.name()) {}
   FIteratorTranslator(const FIterator& iteratorP, FWContainer instanceNameP) : iterator(iteratorP), instanceName(std::move(instanceNameP)), ftreeName(fw::nop()) {}
   FIteratorTranslator(const FIterator& iteratorP) : iterator(iteratorP), instanceName(getDefaultName(iterator)), ftreeName(fw::nop()) {}

   FTreeTranslator getOwnerTranslator() const { return FTreeTranslator(iterator.getOwner(), fw::lc(ftreeName)); }

   FWContainer getClassname() const { return fw::fmt("{}::{}", getOwnerTranslator().classname(), FTreeUtil::getIteratorName(iterator)); }
   FWContainer getQualifiedIteratorName() const { return FTreeUtil::getQualifiedIteratorName(iterator); }
   FWContainer getQualifiedHashtableViewName() const { return FTreeUtil::getQualifiedHashtableViewName(iterator); }

   FWContainer iterableSize() {
      return fw::fmt("{}::iterableSize({})", getClassname(), ftreeName);
   }
   FWContainer iteratedTupleSize(bool useCache = true) { return fw::fmt("{}.iteratedTupleSize({})", instanceName, useCache); }
   FWContainer isLast() { return fw::fmt("{}.isLast()", name()); }
   FWContainer beginAt(const FWContainer& idx, const FWContainer& bounds) {
      assert(!iterator.hasReferencedIterator());
      return fw::fmt("{}::beginAt({}, {}, {})", getClassname(), ftreeName, idx, bounds);
   }

   FWContainer get(const IU& iu);

   FWContainer begin(const FWContainer& param = fw::nop()) { return fw::fmt("{}.begin{}({})", ftreeName, iterator.getIteratorID(), param); }
   FWContainer dereferenceIUs() { return iterator.getIteratedIUs().empty() ? fw::nop() : fw::fmt("[[maybe_unused]] const auto& [{}] = *{};", fw::iter(iterator.getIteratedIUs()), name()); }

   FWContainer fromReferencedIterator(const FIteratorTranslator& other) const {
      assert(iterator.hasReferencedIterator());
      return fw::fmt("{}::fromReferencedIterator({})", getClassname(), other.instanceName);
   }
   FWContainer fromReferencedIterator(const FWContainer& cont) const {
      assert(iterator.hasReferencedIterator());
      return fw::fmt("{}::fromReferencedIterator({})", getClassname(), cont);
   }

   bool hasIteratedIUs() const { return !iterator.getIteratedIUs().empty(); }
   bool hasReferencedIterator() const { return iterator.hasReferencedIterator(); }

   const OrderedIUSet& getIteratedIUs() const { return iterator.getIteratedIUs(); }
   FIteratorTranslator getReferencedIteratorTranslator(FWContainer instanceName = fw::nop()) const;

   static FWContainer getDefaultName(const FIterator& iter) {
      return fw::fmt("fti{}Iterator{}", iter.getOwner().getRootNode().getNodeId(), iter.getIteratorID());
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
