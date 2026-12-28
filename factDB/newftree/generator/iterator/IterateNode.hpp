#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <cassert>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct IterateNode : public FIteratorGenerator {
   const FNode* parent = nullptr;
   // the parent's parent: it decides whether iter<parent> is a bare list cursor or an Iterate<parent>
   // wrapping one, and hence how far *parent has to be dereferenced to reach the stored element
   const FNode* grandParent = nullptr;

   std::unordered_set<size_t> requiredNodes;
   std::unordered_set<size_t> lostComposition;
   std::unordered_set<size_t> availableNodesUpper;
   std::unordered_set<size_t> availableNodesLazy;
   std::unordered_set<size_t> availableNodesLazyUpper;
   bool isReferencedSubtree = false;
   size_t referenceRoot = 0;
   bool isHTVSubtree = false;
   bool hasLostComposition = false;
   bool hasIndexGrandParent = false;
   // The index-backed ancestor this subtree is typed against, inherited all the way down -- the same
   // chain FNodeListTypes threads through `composedIterator` when it names ListType<N>. Without it only
   // the direct child of an index node was recognised as a reference, while ListTypes had already typed
   // the whole subtree as IteratorWrapper<...>, so deeper nodes got a ListIterator over a list they do
   // not own. A node with its own composed view re-types its subtree, so it clears the inherited value.
   const FIterator* indexSubtreeIterator = nullptr;
   // What a node inside an index-backed subtree was actually emitted as a ReferenceIterator into. A child
   // that rides its parent's cursor gets `parent.refCursor()`, whose type is the *parent's* base -- so the
   // child has to name that same base, not the one ListTypes derived. The two differ once index nodes
   // nest, because the depth-1 case below may hand over the merging iterator instead of the index target.
   struct ReferenceBase {
      const FIterator* iterator = nullptr;
      bool useIterationType = false; // whether the name was formed with getQualifiedIterationType
   };
   std::unordered_map<size_t, ReferenceBase> indexReferenceBase;
   // Nodes whose Iterate<N> got a get<iterN>() accessor. Only the three branches that emit a struct of
   // their own do; the emitReferenceStruct ones expose refCursor() instead. A child that wants to be handed
   // its parent's cursor by id has to check this rather than assume it.
   std::unordered_set<size_t> nodesWithGetIterator;

   static FWContainer referenceBaseName(const ReferenceBase& base) {
      return base.useIterationType ? FTreeUtil::getQualifiedIterationType(*base.iterator) : FTreeUtil::getQualifiedIteratorName(*base.iterator);
   }

   IterateNode(FileWriter& o, const FIterator& iter)
      : FIteratorGenerator(o, iter),
        requiredNodes(iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots)),
        lostComposition(iterator.getOwner().collectLostCompositionNodes()),
        availableNodesUpper(iterator.getOwner().collectComposedAvailableNodes(FTree::OnlyUpper)),
        availableNodesLazy(iterator.getOwner().collectComposedAvailableNodes(FTree::LazyNodes)),
        availableNodesLazyUpper(iterator.getOwner().wasMerged() ? iterator.getOwner().getTopTree()->collectComposedAvailableNodes(FTree::LazyNodes) : std::unordered_set<size_t>{}) {
   }

   void visit(const FNodeMerged& node) override { generateIterator(node); }
   void visit(const FNodeOwning& node) override { generateIterator(node); }
   void visit(const FNodeIndex& node) override { generateIterator(node); }
   void visit(const FNodeReferencing& node) override { generateIterator(node); }

   void generateIterator(const FNode& node);
};
// ---------------------------------------------------------------------------------------------------
#if 0
// case 1: fixed node by iterator
// case 2: fixed node by previous tree
// case 3: lazy insertion
// case 4: iterable node
#endif
// ---------------------------------------------------------------------------------------------------
inline void IterateNode::generateIterator(const FNode& node) {
   auto collectedNodes = node.getCollectedNodes();
   assert(collectedNodes.size() >= 1);

   auto useHTV = getHTVModeSetting();
   TemporarySetter tshLC(hasLostComposition,
                         (hasLostComposition && iterator.getOwner().getInsertedNode()->getNodeId() != node.getNodeId()) ||
                            (node.type == FNode::Reference && (availableNodesLazyUpper.contains(node.getCollectedNodes().front()->getNodeId()) || availableNodesLazy.contains(node.getNodeId()) || lostComposition.contains(node.getNodeId()))));
   const bool isUpperTree = iterator.getOwner().getTopTree()->containsNode(isReferencedSubtree ? node : *collectedNodes.front());

   if (node.isRequired(iterator)) {
      nodesWithGetIterator.insert(node.getNodeId());
      out << fw::fmt("struct Iterate{0} : public PseudoListIterator<{1}> {{", node.getNodeId(), FTreeUtil::getIteratorName(iterator)) << fw::endl()
          << fw::fmt("  using PseudoListIterator::PseudoListIterator;") << fw::endl()
          << fw::fmt("  auto get{0}() const {{ return iter->get{0}(); }}", FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("  template <{} Attribute> auto& get() const {{ return iter->get<Attribute>(); }}", FTreePushBack::getPushbackEnum(node)) << fw::endl();
      if (useHTV == HTVMode::LAZY && (isHTVSubtree || node.getComposed() != nullptr)) {
         out << fw::fmt("const auto operator*() const {{ return iter->htv_{}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      } else {
         out << fw::fmt("const {}::Iterator operator*() const {{ return iter->{}; }}", FTreeUtil(node).listType(), FTreeUtil(node).iteratorVar()) << fw::endl();
         for (auto& child : node.getChildren()) {
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl();
            // **this is ListType<N>::Iterator. That is the node's own chain cursor only while the node is
            // stored as its own ChainList; once the parent is index-backed too, ListTypes types this node as
            // a reference into the parent index's tree instead, so the cursor is an Iterate<N> around one and
            // the element sits a further dereference in. Reduces to the previous ***this otherwise.
            out << fw::fmt("  return std::get<{}>({});", node.getIndexIterator() != nullptr ? 1 : FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).elementOf(parent, "**this")) << fw::endl();
            out << fw::fmt("}}") << fw::endl();
         }
      }
      out << fw::fmt("}};") << fw::endl()
          << fw::endl()
          << fw::fmt("auto begin{0}() const {{ return Iterate{0}(*this); }}", node.getNodeId()) << fw::endl()
          << fw::endl();
      // a node below an index-backed node is reached through the index target's iterator, not through the
      // previous tree's -- those two coincide only as long as the index was created one merge step back.
   } else if (useHTV == HTVMode::LAZY && !hasLostComposition && (isReferencedSubtree || isHTVSubtree) && (parent == nullptr || parent->getIndexIterator() == nullptr)) {
      // collectedNodes.front() is the node's id one merge step back, which is only the id the merging
      // iterator declares while that iterator's tree *is* the previous tree. Resolving by pivot IU instead
      // is merge-distance independent, so a base built further back still names an Iterate that exists.
      const FIterator* mergingIterator = isUpperTree ? iterator.getOwner().getTopIterator() : iterator.getOwner().getLowerIterator();
      auto referenceID = isReferencedSubtree || mergingIterator == nullptr ? node.getNodeId() : FTreeUtil::getComposedNodeId(*mergingIterator, node);
      auto iteratorName = mergingIteratorName(isUpperTree);
      auto parentReferenceID = isReferencedSubtree || mergingIterator == nullptr ? parent->getNodeId() : FTreeUtil::getComposedNodeId(*mergingIterator, *parent);

      // A parent that is the reference root, or is itself iterated, hands over its own cursor by id;
      // otherwise this node simply rides along on the parent's cursor. (The latter used to be three
      // separate sub-cases that all rendered the same line.)
      // Handing over the parent's cursor by id needs the parent to actually expose get<iterP>(). A reference
      // root emitted through emitReferenceStruct -- which happens once it sits under an index node -- only
      // has refCursor(), so asking it by id names a member that was never generated.
      const bool parentHandsOverCursor = (parent->getNodeId() == referenceRoot || parent->isRequired(iterator)) && nodesWithGetIterator.contains(parent->getNodeId());
      const bool fixedInMergingIterator = mergingIterator != nullptr && node.isRequired(*mergingIterator);
      std::vector<FWContainer> extraCtors;
      if (parentHandsOverCursor && parent->isRequired(iterator))
         extraCtors.emplace_back(fw::fmt("  Iterate{0}(const {1}& iter_) : ReferenceIterator({2}::Iterate{3}(iter_.getiter{4}())) {{}}", node.getNodeId(), FTreeUtil::getIteratorName(iterator), iteratorName, parentReferenceID, parent->getNodeId()));

      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = std::move(iteratorName),
         .referenceID = referenceID,
         // A node the merging iterator fixes is emitted over there as a PseudoListIterator, built from the
         // owning iterator rather than from a sibling cursor -- and it offers no constructor from a list
         // cursor either. Same distinction the index branches below draw with fixedInMergingIterator.
         .parentCtorArg = parentHandsOverCursor ? fw::fmt("{}::Iterate{}(parent.getiter{}())", mergingIteratorName(isUpperTree), parentReferenceID, parent->getNodeId()) : (fixedInMergingIterator ? fw::fmt("*parent.refCursor().iter") : fw::fmt("parent.refCursor()")),
         .extraCtors = std::move(extraCtors),
         .defaultCtor = true,
         // Only sound while ListType<N> still names this same base. Inside a composed or index-backed
         // subtree ListTypes retargets it at that ancestor instead of the merging iterator, so a
         // constructor from ListType<N>::Iterator would take an unrelated type.
         .listTypeCtor = !availableNodesUpper.contains(parent->getNodeId()) && !fixedInMergingIterator && !isHTVSubtree && indexSubtreeIterator == nullptr,
      });
   } else if (node.getComposed() != nullptr) {
      nodesWithGetIterator.insert(node.getNodeId());
      FTreeTranslator trans(iterator.getOwner());
      // here we should probably fix the issue that every node is properly iterated and we do not have to introduce some special iterators later.
      // No default ctor is emitted, and `using` does not inherit one: since this struct declares its own
      // constructors it stays non-default-constructible, exactly as before.
      out << fw::fmt("struct Iterate{0} : public ListIterator<{1}> {{", node.getNodeId(), FTreeUtil(node).listType()) << fw::endl()
          << fw::fmt("  using ListIterator::ListIterator;") << fw::endl()
          << fw::fmt("  auto& get{}() const {{ return iter; }}", FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("  explicit Iterate{}(const Iterate{}& parent) : ListIterator(parent.get<{}>().begin()) {{ }}", node.getNodeId(), parent->getNodeId(), trans.iuEnum(*node.getIUs().front())) << fw::endl();
      if (parent->isRequired(iterator) && !node.isRequired(iterator))
         out << fw::fmt("  explicit Iterate{}(const {}& iter_) : ListIterator(iter_.get<{}>().begin()) {{}}", node.getNodeId(), FTreeUtil::getIteratorName(iterator), trans.iuEnum(*node.getIUs().front())) << fw::endl();
      if (useHTV == HTVMode::LAZY) {
         out << fw::fmt("  template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl()
             << fw::fmt("    return std::get<1>(*iter).get<Attribute>();") << fw::endl()
             << fw::fmt("  }}") << fw::endl();
      } else {
         out << fw::fmt("  template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl()
             << fw::pushSeparator("else ");
         for (auto& iu : node.getIUs()) {
            out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*iter);", FTreePushBack::getPushbackEnumValue(node, *iu), FTreeUtil(node).getIUIdx(*iu)) << fw::endl();
         }
         out << fw::fmt("  }}") << fw::endl()
             << fw::popSeparator();

         for (auto& child : node.getChildren()) {
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                << fw::fmt("  return std::get<{}>(*iter);", FTreeUtil(node).getChildIdx(*child)) << fw::endl()
                << fw::fmt("}}") << fw::endl();
         }
      }

      auto referenceID = isReferencedSubtree ? node.getNodeId() : collectedNodes.front()->getNodeId();
      auto iteratorName = mergingIteratorName(isUpperTree);
      auto aNodes = iterator.getOwner().collectComposedAvailableNodes(FTree::All);
      out << "//";
      for (auto n : availableNodesLazyUpper)
         out << " " << n;
      out << fw::endl();
      if (useHTV == HTVMode::LAZY) {
         if (node.type == FNode::Reference || node.isRequired(iterator)) {
            out << fw::fmt("auto refCursor() const {{ return {}::Iterate{}(get{}()); }}", iteratorName, referenceID, FTreeUtil(node).iteratorVar()) << fw::endl();
         } else {
            out << fw::fmt("auto refCursor() const {{ return /*{}::begin{}(*/std::get<1>(*iter).get{}()/*)*/; }}", iteratorName, referenceID, FTreeUtil(*collectedNodes.front()).iteratorVar()) << fw::endl();
         }
      }

      // -----------------------------------------
      out << fw::fmt("}};") << fw::endl();
      if (parent == nullptr) {
         out << "// no begin generated for akward root" << fw::endl();
      } else {
         out << fw::fmt("static auto begin{0}(Iterate{1} parent) {{ return Iterate{0}(parent); }}", node.getNodeId(), parent->getNodeId()) << fw::endl()
             << fw::endl();
      }
   } else if (parent->getIndexIterator() == nullptr && indexSubtreeIterator != nullptr && !node.isRequired(iterator)) {
      // Deeper than one level inside an index-backed subtree: the parent is itself a ReferenceIterator,
      // so ride its cursor and delegate to whatever base the parent was emitted against. The id has to be
      // translated by pivot IU -- a node id is only meaningful in its own tree. A list-type constructor is
      // only sound while that base still agrees with what ListTypes named ListType<N>.
      const auto parentBase = indexReferenceBase.contains(parent->getNodeId()) ? indexReferenceBase.at(parent->getNodeId()) : ReferenceBase{indexSubtreeIterator, true};
      indexReferenceBase[node.getNodeId()] = parentBase;
      // A node the base iterator fixes is emitted over there as a PseudoListIterator, which is built from
      // the owning iterator rather than from a sibling cursor -- reach it through the parent's cursor, and
      // do not offer a constructor from a list cursor it could never accept. Same distinction the depth-1
      // case below draws with fixedInMergingIterator.
      const bool fixedInBase = node.isRequired(*parentBase.iterator);
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = referenceBaseName(parentBase),
         .referenceID = FTreeUtil::getComposedNodeId(*parentBase.iterator, node),
         .parentCtorArg = fixedInBase ? "*parent.refCursor().iter" : "parent.refCursor()",
         .defaultCtor = true,
         .listTypeCtor = parentBase.iterator == indexSubtreeIterator && !fixedInBase,
      });
   } else if (parent->getIndexIterator() != nullptr && !node.isRequired(iterator)) {
      bool useRefCursor = hasIndexGrandParent && !parent->isRequired(iterator);
      // A node the merging iterator fixes is emitted over there as a PseudoListIterator, which is built from
      // the owning iterator rather than from a sibling cursor -- so reach through the parent's cursor to it.
      const FIterator* mergingIterator = isUpperTree ? iterator.getOwner().getTopIterator() : iterator.getOwner().getLowerIterator();
      const bool fixedInMergingIterator = mergingIterator != nullptr && node.isRequired(*mergingIterator);
      // riding on the parent's cursor means delegating to the same iterator the parent delegates to; reading
      // the chain entry (std::get<1>) instead hands us the index target's iterator, which is the tree the
      // index points into -- that is only the previous tree as long as the index was created one step back.
      indexReferenceBase[node.getNodeId()] = useRefCursor ? ReferenceBase{isUpperTree ? iterator.getOwner().getTopIterator() : iterator.getOwner().getLowerIterator(), true} : ReferenceBase{parent->getIndexIterator(), false};
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = useRefCursor ? mergingIteratorName(isUpperTree) : FTreeUtil::getQualifiedIteratorName(*parent->getIndexIterator()),
         .referenceID = node.getNodeId(),
         .parentCtorArg = useRefCursor ? (fixedInMergingIterator ? FWContainer("*parent.refCursor().iter") : FWContainer("parent.refCursor()")) : fw::fmt("std::get<1>({})", FTreeUtil(*parent).elementOf(grandParent, "*parent")),
         // .extraCtors = std::move(extraCtors),
         .defaultCtor = true,
         // riding on the parent's cursor: this node has no list of its own here, so there is no list iterator
         // to construct from either
         .listTypeCtor = !useRefCursor && !availableNodesUpper.contains(parent->getNodeId()),
      });
   } else {
      nodesWithGetIterator.insert(node.getNodeId());
      FTreeTranslator trans(iterator.getOwner());
      // we always need a new iterator if the node stems from the upper part but not required.
      out << fw::fmt("struct Iterate{0} : public ListIterator<{1}> {{", node.getNodeId(), FTreeUtil(node).listType()) << fw::endl()
          << fw::fmt("  using ListIterator::ListIterator;") << fw::endl();
      if (parent->getIndexIterator() != nullptr)
         out << fw::fmt("  explicit Iterate{0}(const Iterate{1}& parent) : ListIterator(ListType{0}::Iterator(parent.get<{2}>())) {{}}", node.getNodeId(), parent->getNodeId(), trans.iuEnum(*node.getIUs().front())) << fw::endl();
      else
         out << fw::fmt("  explicit Iterate{}(const Iterate{}& parent) : ListIterator(parent.get<{}>().begin()) {{}}", node.getNodeId(), parent->getNodeId(), trans.iuEnum(*node.getIUs().front())) << fw::endl();
      if ((parent->isRequired(iterator) || parent->isRequiredByReferenceIterator(iterator)) && !node.isRequired(iterator)) {
         if (iterator.hasReferencedIterator() && node.isRequiredByReferenceIterator(iterator)) {
            out << fw::fmt("  explicit Iterate{}(const {}& iter_) : ListIterator(iter_.get{}()) {{}}", node.getNodeId(), FTreeUtil::getIteratorName(iterator), FTreeUtil(node).iteratorVar()) << fw::endl();
         } else {
            out << fw::fmt("  explicit Iterate{}(const {}& iter_) : ListIterator(iter_.get<{}>().begin()) {{}}", node.getNodeId(), FTreeUtil::getIteratorName(iterator), trans.iuEnum(*node.getIUs().front())) << fw::endl();
         }
      }

      out << fw::fmt("  auto& get{}() const {{ return iter; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      if (node.getIndexIterator() != nullptr) {
         out << fw::fmt("  template <{} Attribute> auto& get() const {{ return std::get<1>(*iter).get<Attribute>(); }}", FTreePushBack::getPushbackEnum(node)) << fw::endl();
      } else {
         out << fw::fmt("  template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl()
             << fw::pushSeparator("else ");

         for (auto& iu : node.getIUs()) {
            out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*iter);", FTreePushBack::getPushbackEnumValue(node, *iu), FTreeUtil(node).getIUIdx(*iu)) << fw::endl();
         }
         out << fw::popSeparator()
             << fw::fmt("  }}") << fw::endl();
      }
      for (auto& child : node.getChildren()) {
         out << fw::fmt("template <{} Attribute> auto& get() const {{ return std::get<{}>({}); }}", FTreePushBack::getPushbackEnum(*child), node.getIndexIterator() != nullptr ? 1 : FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).elementOf(parent, "**this")) << fw::endl();
      }
      // operator*, operator++, isLast, operator==, setEnd, empty and size come from ListIterator.
      out << fw::fmt("}};") << fw::endl();
      if (parent == nullptr) {
         out << "// no begin generated for akward root" << fw::endl();
      } else {
         out << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}(parent); }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
         if ((parent->isRequired(iterator) || parent->isRequiredByReferenceIterator(iterator)) && !node.isRequired(iterator))
            out << fw::fmt("auto begin{0}() const {{ return Iterate{0}(*this); }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
         out << fw::endl();
      }
   }

   if (!isReferencedSubtree && !isHTVSubtree && node.type == FNode::Reference)
      referenceRoot = node.getNodeId();
   TemporarySetter tsRef(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsHTV(isHTVSubtree, isHTVSubtree || node.getComposed() != nullptr);
   TemporarySetter tsHIGP(hasIndexGrandParent, parent == nullptr ? false : parent->getIndexIterator() != nullptr);
   TemporarySetter tsGP(grandParent, parent);
   TemporarySetter tsIdx(indexSubtreeIterator, node.getIndexIterator() != nullptr ? node.getIndexIterator() : (node.getComposed() != nullptr ? nullptr : indexSubtreeIterator));
   TemporarySetter tsParent(parent, &node);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
