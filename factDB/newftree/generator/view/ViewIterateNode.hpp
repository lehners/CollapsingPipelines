#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/util/MergedIterateNodeGenerator.hpp"
#include <cassert>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct ViewIterateNode : public MergedIterateNodeGenerator {
   ViewIterateNode(FileWriter& o, const FIterator& iter) : MergedIterateNodeGenerator(o, iter) {}

   // How a non-iterating ("pseudo") node reaches its data through the enclosing view iterator, and
   // which of the optional members it surfaces. The five such cases differ only in these knobs.
   struct PseudoSpec {
      FWContainer source; // e.g. "iter->upper", "iter->lower", "iter->iter7"
      bool refCursorByRef = false; // `auto& refCursor()`
      bool refCursorByValue = false; // `auto refCursor()`
      bool stepping = false; // nullptr-sentinel `operator++` / `isLast`
   };
   void emitPseudoStruct(const FNode& node, const PseudoSpec& spec);

   void generateIterator(const FNode& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void ViewIterateNode::emitPseudoStruct(const FNode& node, const PseudoSpec& spec) {
   out << fw::fmt("struct Iterate{0} : public PseudoListIterator<{1}> {{", node.getNodeId(), FTreeUtil::getIteratorName(iterator)) << fw::endl()
       << fw::fmt("  using PseudoListIterator::PseudoListIterator;") << fw::endl();
   // A plain `if`, not fw::condition: the latter evaluates its arguments eagerly, and `parent` is null
   // at the root node.
   if (parent != nullptr)
      out << fw::fmt("  Iterate{}(const Iterate{}& iter_) : PseudoListIterator(iter_) {{ }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
   if (spec.stepping)
      out << fw::fmt("  Iterate{}& operator++() {{ iter = nullptr; return *this; }}", node.getNodeId()) << fw::endl()
          << fw::fmt("  bool isLast() const {{ return iter == nullptr; }}") << fw::endl();
   out << fw::fmt("  template <{} Attribute> auto& get() const {{ return {}.get<Attribute>(); }}", FTreePushBack::getPushbackEnum(node), spec.source) << fw::endl();
   if (spec.refCursorByRef)
      out << fw::fmt("  auto& refCursor() const {{ return {}; }}", spec.source) << fw::endl();
   else if (spec.refCursorByValue)
      out << fw::fmt("  auto refCursor() const {{ return {}; }}", spec.source) << fw::endl();
   out << fw::fmt("}};") << fw::endl();
}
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
inline void ViewIterateNode::generateIterator(const FNode& node) {
   auto collectedNodes = node.getCollectedNodes();
   assert(collectedNodes.size() >= 1);

   const bool isUpperTree = upper.getFTree().containsNode(isReferencedSubtree ? node : *collectedNodes.front());

   if (isUpperTree && availableNodesAll.contains(node.getNodeId())) {
      // these nodes are already flat in the previous tree => we can just provide an iterator
      // required node, here we need to maintain a reference to the HTV to be able to iterate the lower tree later
      emitPseudoStruct(node, {.source = "iter->upper", .refCursorByRef = true});
      out << fw::fmt("auto begin{0}() const {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl();

      if (parent) {
         out << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}(parent); }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
      }

      out << fw::fmt("auto get{0}() const {{ return Iterate{1}{{ *this }}; }}", FTreeUtil(node).iteratorVar(), node.getNodeId()) << fw::endl();
   } else if (isUpperTree && node.isRequired(iterator)) {
      // the node is not available, but it is required, I.e., the node gets flattened by this node and the subsequent iterator should see it as flat
      emitPseudoStruct(node, {.source = fw::fmt("iter->{}", FTreeUtil(node).iteratorVar()), .refCursorByValue = true});
      out << fw::fmt("auto begin{0}() const {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl();
   } else if (isUpperTree) {
      // the node is not available and is not flattened, i.e. its iterator is just forwarded to the subsequent trees
      // In HTVMode::NONE no hashtable views exist, so the delegate is always a plain iterator.
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = upper.getMergingIteratorTranslator().getQualifiedIteratorName(),
         .referenceID = isReferencedSubtree ? node.getNodeId() : collectedNodes.front()->getNodeId(),
         .parentCtorArg = fw::fmt("parent.refCursor()"),
         .relink = true,
      });
      if (availableNodesAll.contains(parent->getNodeId())) {
         out << fw::fmt("auto begin{0}() const {{ return Iterate{0}(begin{1}()); }}", node.getNodeId(), parent->getNodeId());
      }
   } else if (!isUpperTree && node == *iterator.getOwner().getInsertedNode()) {
      // 3. in lower tree & the root node: since we are using a view, nothing should be iterated
      assert(availableNodesAll.contains(parent->getNodeId()));
      emitPseudoStruct(node, {.source = "iter->lower", .stepping = true});
      out << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}{{ parent }}; }}", node.getNodeId(), parent->getNodeId()) << fw::endl()
          << fw::fmt("auto begin{0}() {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl()
          << fw::fmt("auto getiter{0}() const {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl();
   } else if (!isUpperTree && availableNodesAll.contains(node.getNodeId())) {
      emitPseudoStruct(node, {.source = "iter->lower"});
      out << fw::fmt("auto begin{0}() const {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl()
          << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}(parent); }}", node.getNodeId(), parent->getNodeId()) << fw::endl();
   } else if (!isUpperTree && node.isRequired(iterator)) {
      emitPseudoStruct(node, {.source = fw::fmt("iter->{}", FTreeUtil(node).iteratorVar()), .refCursorByValue = true});
      out << fw::fmt("auto begin{0}() const {{ return Iterate{0}{{ *this }}; }}", node.getNodeId()) << fw::endl();
   } else if (!isUpperTree && isReferencedSubtree) {
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = FTreeUtil::getQualifiedIteratorName(*lower.getFTree().getMergingIterator()),
         .referenceID = node.getNodeId(), // since referenced node
         .parentCtorArg = fw::fmt("parent.refCursor()"),
         .relink = true,
      });
   } else if (!isUpperTree && node.type == FNode::Reference) {
      std::vector<FWContainer> extraCtors;
      extraCtors.emplace_back(fw::fmt("  Iterate{}(const {}& iter_) : ReferenceIterator(iter_.lower) {{ }}", node.getNodeId(), FTreeUtil::getIteratorName(iterator)));
      emitReferenceStruct({
         .node = &node,
         .parent = parent,
         .baseIterator = FTreeUtil::getQualifiedIteratorName(*lower.getFTree().getMergingIterator()),
         .referenceID = node.getNodeId(), // since referenced node
         .parentCtorArg = fw::fmt("parent.iter->lower"),
         .extraCtors = std::move(extraCtors),
      });
      out << fw::fmt("auto begin{0}() const {{ return Iterate{0}(*this); }}", node.getNodeId()) << fw::endl();
   } else {
      // lower tree, not available & not referenced
      // operator*, operator++, isLast, operator==, setEnd, empty and size come from ListIterator; the
      // cursor member it provides is called `iter` (this branch used to call it `iterator`).
      out << fw::fmt("struct Iterate{0} : public ListIterator<{1}> {{", node.getNodeId(), FTreeUtil(node).listType()) << fw::endl()
          << fw::fmt("  using ListIterator::ListIterator;") << fw::endl()
          << fw::pushSeparator("else ")
          << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl();
      for (const auto* iu : node.getIUs()) {
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*iter);", FTreePushBack::getPushbackEnumValue(node, *iu), FTreeUtil(node).getIUIdx(*iu)) << fw::endl();
      }
      out << fw::popSeparator()
          << fw::fmt("  }}") << fw::endl();
      for (auto& child : node.getChildren()) {
         if (child->type == FNode::Reference)
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                << fw::fmt("  return std::get<{}>(*iter);", FTreeUtil(node).getChildIdx(*child)) << fw::endl()
                << fw::fmt("}}") << fw::endl();
      }
      out << fw::fmt("}};") << fw::endl();
      if (auto parentCollectedNodes = parent->getCollectedNodes(); parentCollectedNodes.size() > 1) {
         size_t oldTupleIdx = 0;
         const FNode& oldParent = getReferencedNodeParent(*collectedNodes.front(), oldTupleIdx);
         size_t oldChildIdx = 0;
         for (auto& c : oldParent.getChildren()) { // for some reason getChildIdx does not work here properly
            if (c->getNodeId() == collectedNodes.front()->getNodeId())
               break;
            oldChildIdx++;
         }
         out << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}{{ std::get<{2}>(*std::get<{3}>(*parent)).begin() }}; }}", node.getNodeId(), parent->getNodeId(), FTreeUtil(oldParent).getChildIdx(oldChildIdx), oldTupleIdx) << fw::endl();
      } else {
         out << fw::fmt("static auto begin{0}(const Iterate{1}& parent) {{ return Iterate{0}{{ std::get<{2}>(**parent).begin() }}; }}", node.getNodeId(), parent->getNodeId(), FTreeUtil(*parent).getChildIdx(node)) << fw::endl();
      }
   }

   if (!isReferencedSubtree && node.type == FNode::Reference)
      referenceRoot = node.getNodeId();
   TemporarySetter ts(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsParent(parent, &node);

   out << fw::endl();
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
