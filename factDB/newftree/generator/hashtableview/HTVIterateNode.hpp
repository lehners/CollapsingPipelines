#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/util/MergedIterateNodeGenerator.hpp"
#include <cassert>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVIterateNode : public MergedIterateNodeGenerator {
   // Distinct from the base's availableNodesAll (FTree::All) -- see the note there.
   std::unordered_set<size_t> availableNodes; // FTree::IgnoreLowerRoots
   std::unordered_set<size_t> availableNodesComposedLazy; // FTree::LazyNodes
   bool composedIterator = false;
   bool hasIndexGrandParent = false;
   bool isIndexSubtreeReference = false;
   bool isIndexSubtree = false;
   // nodes emitted as HTChainIterator/HTChainStepIterator, i.e. the ones that carry the view pointer `htv`.
   // A child of such a node can read the chain entry directly; a child of a ReferenceIterator cannot.
   std::unordered_set<size_t> htChainIterators;
   // The subset of htChainIterators that reads from the *lower* half (cases 3 and 4). Those expose no
   // refCursor() -- only the upper case 1 does -- so a child of one has to be handed the chain entry.
   std::unordered_set<size_t> lowerChainIterators;

   HTVIterateNode(FileWriter& o, const FIterator& iter)
      : MergedIterateNodeGenerator(o, iter),
        availableNodes(iter.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots)),
        availableNodesComposedLazy(iter.getOwner().collectComposedAvailableNodes(FTree::LazyNodes)) {
   }

   // Qualified name of the thing the lower half's nodes delegate to: a hashtable view if the lower
   // tree is itself composed, otherwise a plain iterator.
   FWContainer lowerMergingIteratorName() const {
      const FIterator& mergingIterator = *lower.getFTree().getMergingIterator();
      return lower.isComposedTree() ? FTreeUtil::getQualifiedHashtableViewName(mergingIterator) : FTreeUtil::getQualifiedIteratorName(mergingIterator);
   }
   // Expression reaching the list that holds `node` inside the dereferenced parent iterator.
   FWContainer childListExpression(const FNode& node, const std::vector<const FNode*>& collectedNodes);
   // The lower tree's iterator stored in the chain entry `viewExpr` points at. With the HTV cache on,
   // the entry value is a {size, iterator} pair and the iterator is the second element.
   static FWContainer lowerChainEntry(std::string_view viewExpr) {
      return SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get() ? fw::fmt("std::get<1>({}->lower->val)", viewExpr) : fw::fmt("{}->lower->val", viewExpr);
   }

   void generateOperatorStar(const FNode& node, std::vector<const FNode*>& collectedNodes, FWContainer prefix) const;
   void generateGetLower(const FNode& node) const;
   void generateGetUpper(const FNode& node, const std::vector<const FNode*>& collectedNodes) const;
   void generateGetReferencedChild(const FNode& node, const std::vector<const FNode*>& collectedNodes, FWContainer prefix) const;

   void generateIterator(const FNode& node) override;
};
// ---------------------------------------------------------------------------------------------------
#if 0
// case 1: upper tree and fixed
// case 2a: upper tree and iterable, composed tree
// case 2b: upper tree and iterable, we are the first ones
// case 3: lower tree and root: iterate only HT but not node
// case 4: lower tree and iterable
// case 5: lower tree and fixed => not iterable
#endif
// ---------------------------------------------------------------------------------------------------
inline FWContainer HTVIterateNode::childListExpression(const FNode& node, const std::vector<const FNode*>& collectedNodes) {
   if (parent->getCollectedNodes().size() <= 1)
      return fw::fmt("std::get<{}>(**parent).begin()", FTreeUtil(*parent).getChildIdx(node));

   size_t oldTupleIdx = 0;
   const FNode& oldParent = getReferencedNodeParent(*collectedNodes.front(), oldTupleIdx);
   size_t oldChildIdx = 0;
   for (auto& c : oldParent.getChildren()) { // for some reason getChildIdx does not work here properly
      if (c->getNodeId() == collectedNodes.front()->getNodeId())
         break;
      oldChildIdx++;
   }
   // NB: this used to pass node/parent ids as the two tuple indices -- the format string has two
   // placeholders and was handed four arguments, so the intended indices were silently dropped.
   return fw::fmt("std::get<{}>(*std::get<{}>(*parent)).begin()", FTreeUtil(oldParent).getChildIdx(oldChildIdx), oldTupleIdx);
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIterateNode::generateIterator(const FNode& node) {
   auto collectedNodes = node.getCollectedNodes();
   assert(collectedNodes.size() >= 1);

   collectParents(collectedNodes);

   const bool isUpperTree = upper.getFTree().containsNode(isReferencedSubtree ? node : *collectedNodes.front());
   TemporarySetter tsISR(isIndexSubtreeReference, isIndexSubtreeReference || node.referencesIndexNode());
   TemporarySetter tsIS(isIndexSubtree, isIndexSubtree || node.type == FNode::Index);

   if (isUpperTree && availableNodesUpper.contains(node.getNodeId())) { // case 1: node was fixed in upper tree
      // required node, here we neeed to maintain a reference to the HTV to be able to iterate the lower tree later
      // if (isUpperTree && availableNodes.contains(node.getNodeId())) { // case 1: node was fixed in upper tree
      htChainIterators.insert(node.getNodeId());
      out << fw::fmt("struct Iterate{0} : public HTChainIterator<{1}> {{", node.getNodeId(), FTreeUtil::getHashtableViewName(iterator)) << fw::endl()
          << fw::fmt("  using HTChainIterator::HTChainIterator;") << fw::endl()
          << fw::fmt("  Iterate{}() = default;", node.getNodeId()) << fw::endl();
      if (parent != nullptr) {
         // Copies the pointer rather than dereferencing it: parent.htv may legitimately be null.
         out << fw::fmt("  Iterate{}(const Iterate{}& parent) : HTChainIterator(parent.htv) {{}}", node.getNodeId(), parent->getNodeId()) << fw::endl();
      }

      generateOperatorStar(node, collectedNodes, "htv->upper");
      generateGetUpper(node, collectedNodes);
      generateGetReferencedChild(node, collectedNodes, "htv->upper");
      // operator== and setEnd come from HTChainIterator.
      out << fw::fmt("  bool isLast() const {{ return chainExhausted(); }}") << fw::endl()
          << fw::fmt("  bool empty() const {{ return chainExhausted(); }}") << fw::endl()
          << fw::fmt("  auto& refCursor() const {{ return htv->upper; }}") << fw::endl()
          << fw::fmt("}};") << fw::endl()
          << fw::fmt("Iterate{0} relink{0}(const Iterate{0}&) {{ return {{ *this }}; }}", node.getNodeId()) << fw::endl();
      if (parent == nullptr) {
         out << fw::fmt("Iterate{0} begin{0}() {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl();
      } else {
         out << fw::fmt("static Iterate{0} begin{0}(const Iterate{1}& parent) {{ return Iterate{0}(parent); }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
      }

      if (!iterator.getRequiredNodeIDs().contains(node.getNodeId())) // otherwise the function is generated by the iterator variable generator
         out << fw::fmt("auto get{0}() {{ return Iterate{1}{{ *this }}; }}", FTreeUtil(node).iteratorVar(), node.getNodeId()) << fw::endl();
   } else if (isUpperTree) {
      // case 2a: node is not available but we have already a composed tree as upper => node is available
      auto referenceID = isReferencedSubtree ? node.getNodeId() : collectedNodes.front()->getNodeId();
      auto iteratorName = upper.isComposedTree() ? upper.getMergingIteratorTranslator().getQualifiedHashtableViewName() : upper.getMergingIteratorTranslator().getQualifiedIteratorName();
      // We reach a border and have to start a new iterator when the parent stems from a composed node:
      // then nothing has to be iterated and the parent's iterator can be used directly.
      const bool atComposedBorder = availableNodesUpper.contains(parent->getNodeId()) && upper.getFTree().isComposedTree();
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = std::move(iteratorName),
         .referenceID = referenceID,
         .parentCtorArg = atComposedBorder ? fw::fmt("parent.getiter{}()", getReferencedNodeParent(*collectedNodes.front()).getNodeId()) : fw::fmt("parent.refCursor()"),
         .defaultCtor = true,
         .listTypeCtor = !availableNodesUpper.contains(node.getNodeId()) && !availableNodesAll.contains(node.getNodeId()) && !isIndexSubtreeReference,
         .relink = true,
      });

      if (parent != nullptr && availableNodes.contains(node.getNodeId())) {
         out << fw::fmt("auto get{}() const {{ return upper.getiter{}(); }}", FTreeUtil(node).iteratorVar(), referenceID) << fw::endl();
      }
   } else if (!isUpperTree && node == *iterator.getOwner().getInsertedNode()) { // 3. in lower tree & the root node: we have to iterate the HT here
      // here are all single node trees caught. So after this case, no single node subtrees should remain
      assert(availableNodes.contains(parent->getNodeId()));
      htChainIterators.insert(node.getNodeId());
      lowerChainIterators.insert(node.getNodeId());
      out << fw::fmt("struct Iterate{0} : public HTChainStepIterator<{1}> {{", node.getNodeId(), FTreeUtil::getHashtableViewName(iterator)) << fw::endl()
          << fw::fmt("  using HTChainStepIterator::HTChainStepIterator;") << fw::endl()
          << fw::fmt("  Iterate{}() = default;", node.getNodeId()) << fw::endl()
          << fw::fmt("  Iterate{}(const Iterate{}& parent) : HTChainStepIterator(parent.htv) {{ }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
      bool useHTVCache = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get();
      generateOperatorStar(node, collectedNodes, useHTVCache ? "std::get<1>(htv->lower->val)" : "htv->lower->val");
      generateGetLower(node);
      generateGetReferencedChild(node, collectedNodes, useHTVCache ? "std::get<1>(htv->lower->val)" : "htv->lower->val");
      // operator++, isLast, operator== and setEnd come from HTChainStepIterator.
      out << fw::fmt("}};") << fw::endl()
          << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}{{ parent }}; }}", node.getNodeId(), parent->getNodeId()) << fw::endl()
          << fw::fmt("auto begin{0}() {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl() // this is a convenience function for the IteratedTupleSize calculation.
          // begin{0}() only rebinds to the view, it does not rewind: the chain cursor lives in the view
          // (`lower`), not in Iterate{0}. Restarting the chain for a new sibling position needs this.
          << fw::fmt("auto restart{0}() {{ lower = lowerBegin; return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl()
          << fw::fmt("Iterate{0} relink{0}(const Iterate{0}&) {{ return {{ *this }}; }}", node.getNodeId()) << fw::endl();
      // we can always use the iterator with no parameter since the parent is required/flat by construction.
   } else if (!isUpperTree && /*node.isRequired(iterator) &&*/ availableNodes.contains(node.getNodeId())) {
      htChainIterators.insert(node.getNodeId());
      lowerChainIterators.insert(node.getNodeId());
      out << fw::fmt("struct Iterate{0} : public HTChainIterator<const {1}> {{", node.getNodeId(), FTreeUtil::getHashtableViewName(iterator)) << fw::endl()
          << fw::fmt("  using HTChainIterator::HTChainIterator;") << fw::endl();
      bool useHTVCache = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get();
      generateOperatorStar(node, collectedNodes, useHTVCache ? "std::get<1>(htv->lower->val)" : "htv->lower->val");
      generateGetLower(node);
      generateGetReferencedChild(node, collectedNodes, useHTVCache ? "std::get<1>(htv->lower->val)" : "htv->lower->val");
      out << fw::fmt("Iterate{}(const Iterate{}& parent) : HTChainIterator(parent.htv) {{ }}", node.getNodeId(), parent->getNodeId()) << fw::endl()
          << fw::fmt("  Iterate{}() = default;", node.getNodeId()) << fw::endl()
          // Deliberately not chainExhausted(): this variant reports itself as never empty, and it
          // exposes no isLast() at all. operator== and setEnd come from HTChainIterator.
          << fw::fmt("  bool empty() {{ return false; }}") << fw::endl()
          << fw::fmt("}};") << fw::endl()
          << fw::fmt("Iterate{0} relink{0}(const Iterate{0}&) {{ return Iterate{0}{{ this }}; }}", node.getNodeId()) << fw::endl()
          << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}{{ parent }}; }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
      if (!node.isRequired(iterator)) // otherwise the function is generated by the iterator variable generator
         out << fw::fmt("auto getiter{0}() const {{ return Iterate{0}{{ this }}; }}", node.getNodeId()) << fw::endl();
   } else if (!isUpperTree && isReferencedSubtree) {
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = lowerMergingIteratorName(),
         .referenceID = node.getNodeId(), // since referenced node
         .parentCtorArg = fw::fmt("parent.refCursor()"),
         .listTypeCtor = true,
         .relink = true,
      });
   } else if (!isUpperTree && node.type == FNode::Reference) {
      // reading the chain entry needs the parent to hold the view; a parent that is itself a
      // ReferenceIterator has no `htv` and hands over its cursor instead.
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = lowerMergingIteratorName(),
         .referenceID = node.getNodeId(), // since referenced node
         .parentCtorArg = htChainIterators.contains(parent->getNodeId()) ? fw::fmt("std::get<1>(parent.htv->lower->val)") : fw::fmt("parent.refCursor()"),
         .defaultCtor = true,
         // Inside an index-backed subtree ListTypes retargets ListType<N> at the nearest index ancestor,
         // while this struct delegates to the lower merging iterator -- the two are different types there,
         // so a constructor from ListType<N>::Iterator would not compile. Case 2a already guards this way.
         .listTypeCtor = !isIndexSubtree,
         .relink = true,
      });
   } else {
      // A parent emitted as a lower HTChainIterator has no refCursor() and cannot be dereferenced into
      // a child list either -- the only way to its subtree is the chain entry it points at. Checked
      // before hasIndexGrandParent, which otherwise reaches for a refCursor() that does not exist.
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = lowerMergingIteratorName(),
         .referenceID = node.getNodeId(), // since referenced node
         // childListExpression indexes into **parent, which only reaches a stored element when the parent
         // itself carries the view (an HTChainIterator). A parent emitted as a ReferenceIterator has no such
         // element to index -- the only way on is the cursor it hands over.
         .parentCtorArg = lowerChainIterators.contains(parent->getNodeId()) ? lowerChainEntry("parent.htv") : (htChainIterators.contains(parent->getNodeId()) && !hasIndexGrandParent ? childListExpression(node, collectedNodes) : FWContainer("parent.refCursor()")),
         .relink = true,
      });
   }

   if (!isReferencedSubtree && node.type == FNode::Reference)
      referenceRoot = node.getNodeId();
   TemporarySetter ts(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsHIGP(hasIndexGrandParent, parent == nullptr ? false : parent->type == FNode::Index);
   TemporarySetter tsParent(parent, &node);

   bool isComposedReferenced = false;
   for (auto& composedRef : node.getCollectedNodes()) {
      if (composedRef->getComposed() != nullptr) {
         isComposedReferenced = true;
         break;
      }
   }

   TemporarySetter tsCI(composedIterator, composedIterator || isComposedReferenced);

   out << fw::endl();
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIterateNode::generateOperatorStar(const FNode& node, std::vector<const FNode*>& collectedNodes, FWContainer prefix) const {
   if (collectedNodes.size() == 1) {
      // Construct the cursor explicitly rather than returning it. Where ListType<N>::Iterator is itself an
      // Iterate<...> wrapping a list cursor -- which is what an index-backed node below another index node
      // resolves to -- get<N>Ref() hands over the bare cursor, and ListIterator's constructor from it is
      // explicit, so copy-initialising the return value does not compile. When the types already agree this
      // is just a copy.
      out << fw::fmt("  const {0}::Iterator operator*() const {{ return {0}::Iterator({1}.get{2}Ref()); }}", FTreeUtil(node).listType(), prefix, FTreeUtil(isReferencedSubtree || isIndexSubtree ? node : *collectedNodes.front()).iteratorVar()) << fw::endl();
   } else {
      auto iterNodes = fw::iter(collectedNodes | std::views::transform([&](const FNode* n) { return fw::fmt("{}.get{}Ref()", prefix, FTreeUtil(*n).iteratorVar()); }));
      out << fw::pushSeparator(", ")
          << fw::fmt("  auto operator*() const {{ return std::make_tuple({}); }}", iterNodes) << fw::endl()
          << fw::popSeparator();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIterateNode::generateGetUpper(const FNode& node, const std::vector<const FNode*>& collectedNodes) const {
   bool isComposed = upper.getFTree().isComposedTree();
   if (isComposed)
      for (auto* n : collectedNodes)
         out << fw::fmt("auto get{0}() const {{ return htv->upper.get{0}(); }}", FTreeUtil(*n).iteratorVar()) << fw::endl();

   out << fw::pushSeparator("else ")
       << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl();
   for (auto* n : collectedNodes) {
      for (auto* iu : n->getIUs()) {
         auto prefix = isComposed ? fw::fmt("get{}()", FTreeUtil(*n).iteratorVar()) : "htv->upper";
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return {}.get<{}::{}>();", FTreePushBack::getPushbackEnumValue(node, *iu), prefix, upper.classname(), iu) << fw::endl();
      }
   }
   out << fw::popSeparator()
       << fw::fmt("}}") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIterateNode::generateGetLower(const FNode& node) const {
   out << fw::pushSeparator("else ")
       << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl();
   bool useHTVCache = SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get();
   auto prefix = useHTVCache ? "std::get<1>(htv->lower->val)" : "htv->lower->val";
   for (const auto* iu : node.getIUs()) {
      out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return {}.get<{}::{}>();", FTreePushBack::getPushbackEnumValue(node, *iu), prefix, lower.classname(), iu) << fw::endl();
   }

   out << fw::popSeparator()
       << fw::fmt("}}") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void HTVIterateNode::generateGetReferencedChild(const FNode& node, const std::vector<const FNode*>& collectedNodes, FWContainer prefix) const {
   const FNode* insertedNode = iterator.getOwner().getInsertedNode();
   for (auto& child : node.getChildren()) {
      // An index-backed child hangs inside the iterator stored in the chain entry, so it has to be reached
      // through that iterator instead of through the view. The view's own lower root is index-backed too,
      // but it *is* the view -- for that one `return *htv;` below stays right.
      const bool indexBackedChild = child->getIndexIterator() != nullptr && (insertedNode == nullptr || !(*child == *insertedNode));
      if (child->type == FNode::Reference || isReferencedSubtree || node.type == FNode::Reference || indexBackedChild) {
         if (collectedNodes.size() > 1) {
            assert(collectedParents.contains(child->getNodeId()));
            const FNode& colParent = *collectedParents.find(child->getNodeId())->second;
            auto childIdx = 0;
            for (auto& c : colParent.getChildren()) {
               if (c->getNodeId() == child->getNodeId())
                  break;
               childIdx++;
            }

            auto parentIdx = 0;
            for (const auto* col : collectedNodes) {
               if (col->getNodeId() == colParent.getNodeId())
                  break;
               parentIdx++;
            }
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                << fw::fmt("  return std::get<{}>(*std::get<{}>(**this));", FTreeUtil(colParent).getChildIdx(childIdx), parentIdx) << fw::endl()
                << fw::fmt("}}") << fw::endl();
         } else if (getHTVModeSetting() == HTVMode::LAZY || composedIterator || (!node.getCollectedNodes().empty() && node.getCollectedNodes().front()->getComposed() != nullptr)) {
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                << fw::fmt("  return {}.get<Attribute>();", prefix) << fw::endl()
                << fw::fmt("}}") << fw::endl();
         } else {
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                //<< fw::fmt("  return {}.get<Attribute>();", prefix) << fw::endl()
                << fw::fmt("  return std::get<{}>(***this);", FTreeUtil(node).getChildIdx(*child)) << fw::endl()
                << fw::fmt("}}") << fw::endl();
         }
      } else {
         out << fw::fmt("template <PBEnum{} Attribute> auto& get() const {{ return *htv; }}", child->getNodeId()) << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
