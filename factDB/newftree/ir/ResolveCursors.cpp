#include "factDB/newftree/ir/ResolveCursors.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include <algorithm>
#include <cassert>
#include <stdexcept>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// The slot `node` occupies in its parent's element tuple, per the parent's own resolved layout.
uint32_t slotInParent(const IRProgram& program, const LayoutMap& layout, NodeRef parent, NodeRef node) {
   const auto& children = program[parent].children;
   const auto it = std::find(children.begin(), children.end(), node);
   assert(it != children.end());
   const auto idx = static_cast<size_t>(it - children.begin());
   // A ChainList (LAZY, a real tree's Index node or a Reference onto one) has no slots: what sits below it is
   // reached through the chain entries' stored iterators. Out-of-range here would be undefined behaviour.
   const auto& slots = layout.at(parent).slots.children;
   if (idx >= slots.size())
      throw std::logic_error("childSlot: node " + std::to_string(program[node].legacyId) + " has no slot in parent " +
                             std::to_string(program[parent].legacyId) + " (a ChainList, or not its child)");
   return slots[idx];
}
// ---------------------------------------------------------------------------------------------------
// The nearest iterator on `iter`'s reference chain that requires `node` itself: there the node is Fixed, so a
// Delegated cursor always wraps a non-stepping one.
IterRef findDelegate(const IRProgram& program, IterRef iter, NodeRef node) {
   IterRef cur = program[iter].referenced;
   while (cur.valid()) {
      if (program[cur].isRequired(node))
         return cur;
      cur = program[cur].referenced;
   }
   assert(false && "findDelegate called for a node that is not required by iter's reference chain");
   return {};
}
// ---------------------------------------------------------------------------------------------------
// Throws unless the owned cursor for `node` (below a ChainList, stepped by `iter` but not by the build side) is a shape
// the emitters generate: directly below its anchor, or below a node `iter` owns there or each entry pins. Its list is
// in the current entry's element, or in the owned parent's element at the build side's slot.
void requireSupportedOwnedChainNode(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   const ChainPosition pos = chainPosition(program, iter, layout, node);
   const NodeRef parent = program[node].parent;
   const bool sameAnchor = parent != pos.chain && chainPosition(program, iter, layout, parent).chain == pos.chain;
   const bool belowOwned = sameAnchor && ownsBelowChain(program, iter, layout, parent);
   // Below a pinned node the list is in the pinned element, which the entry holds: read as if below the anchor.
   const bool belowPinned = sameAnchor && pinnedByEntry(program, iter, layout, parent);
   if ((parent != pos.chain && !belowOwned && !belowPinned) || !pos.inBuild.valid())
      throw std::logic_error("resolveCursors: node " + std::to_string(program[node].legacyId) + " below the ChainList of node " +
                             std::to_string(program[pos.chain].legacyId) + " is stepped by FactorizedIterator" +
                             std::to_string(program[iter].legacyId) + " but not by the chain's build-side iterator, and is " +
                             "neither directly below the ChainList nor below another node it steps or each entry pins there; a cursor over that is not generated yet");
}
// ---------------------------------------------------------------------------------------------------
// LAZY: whether `node`, below a ChainList, gets a list cursor of the reader's own although the reader does not step it:
// no entry pins it and its parent is reader-owned (or such a list cursor). The build side builds its cursor from a
// parent cursor the reader does not have, so it cannot be borrowed.
bool ownListBelowChain(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   const ChainPosition pos = chainPosition(program, iter, layout, node);
   const NodeRef parent = program[node].parent;
   if (!pos.valid() || !pos.inBuild.valid() || parent == pos.chain || ownsBelowChain(program, iter, layout, node) || pinnedByEntry(program, iter, layout, node))
      return false;
   if (layout.at(parent).kind == IRLayout::Kind::ChainList)
      return false;
   return ownsBelowChain(program, iter, layout, parent) || ownListBelowChain(program, iter, layout, parent);
}
// ---------------------------------------------------------------------------------------------------
// LAZY: the inner ChainList `node` hangs off, when the reader has its own list cursor over it (ownListBelowChain):
// the node is read through that cursor's entry like a node below an anchor. Invalid otherwise.
NodeRef ownListChainAnchor(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   const NodeRef parent = program[node].parent;
   if (!parent.valid() || layout.at(parent).kind != IRLayout::Kind::ChainList || !ownListBelowChain(program, iter, layout, parent))
      return {};
   return parent;
}
// ---------------------------------------------------------------------------------------------------
void setAxes(IRCursor& cursor, CursorShape shape, CursorSource source, Stepping stepping, Ownership ownership) {
   cursor.shape = shape;
   cursor.source = source;
   cursor.stepping = stepping;
   cursor.ownership = ownership;
   cursor.deferred = Deferred::No;
}
// ---------------------------------------------------------------------------------------------------
IRCursor resolveOne(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, NodeRef node) {
   const IRIterator& iter = program[iterRef];
   const IRNode& irNode = program[node];

   IRCursor cursor;
   cursor.node = node;
   cursor.parent = irNode.parent;
   cursor.owner = iterRef;

   // Below a ChainList nothing has storage here: every node is a position in the build side's tree, reached through
   // the current entry of its anchor (IRChainQuery.hpp).
   if (const ChainPosition pos = chainPosition(program, iterRef, layout, node); pos.valid()) {
      if (layout.at(irNode.parent).kind != IRLayout::Kind::ChainList) {
         // The parent's element is the build side's, so the slot is the build side's (a ChainList parent has none).
         const NodeRef parentInBuild = program.translate(irNode.parent, pos.build.owner());
         if (!parentInBuild.valid() || !pos.inBuild.valid())
            throw std::logic_error("resolveCursors: node " + std::to_string(irNode.legacyId) + " or its parent has no counterpart on the build side of the ChainList of node " +
                                   std::to_string(program[pos.chain].legacyId));
         const auto& buildChildren = program[parentInBuild].children;
         const auto it = std::find(buildChildren.begin(), buildChildren.end(), pos.inBuild);
         if (it == buildChildren.end())
            throw std::logic_error("resolveCursors: node " + std::to_string(irNode.legacyId) + " has no counterpart below " +
                                   std::to_string(program[parentInBuild].legacyId) + " on the chain's build side");
         cursor.slotInParent = resolveSlots(program[parentInBuild]).children.at(static_cast<size_t>(it - buildChildren.begin()));
      }
      if (ownsBelowChain(program, iterRef, layout, node)) {
         // This iterator steps the node itself; the entry holds its whole list. Like any node it requires, its
         // cursor reads this iterator's own position, which begins from that list.
         requireSupportedOwnedChainNode(program, iterRef, layout, node);
         setAxes(cursor, CursorShape::Fixed, CursorSource::EnclosingIterator, Stepping::None, Ownership::Pinned);
         cursor.steps = false;
         cursor.ownsAttributes = false;
         return cursor;
      }
      if (ownListBelowChain(program, iterRef, layout, node)) {
         // A list cursor of the reader's own over the node's list in its parent's element (slot set above).
         setAxes(cursor, CursorShape::List, CursorSource::ParentSlot, Stepping::Own, Ownership::Private);
         cursor.steps = true;
         cursor.ownsAttributes = true;
         return cursor;
      }
      if (const NodeRef anchor = ownListChainAnchor(program, iterRef, layout, node); anchor.valid()) {
         // Below a ChainList the reader holds a list cursor of its own over: borrow the cursor of that inner chain's
         // build side, read through the entry the reader's cursor is at (ir/CtorArg.hpp's FromAnchorEntry).
         setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::None, Ownership::Pinned);
         cursor.delegate = program[chainIndexNode(program, layout, anchor)].indexIter;
         cursor.delegateNode = program.translate(node, cursor.delegate.owner());
         cursor.anchorChain = anchor;
         if (!cursor.delegateNode.valid())
            throw std::logic_error("resolveCursors: node " + std::to_string(irNode.legacyId) + " below the ChainList of node " +
                                   std::to_string(program[anchor].legacyId) + " has no counterpart in that chain's build side");
         cursor.steps = false;
         cursor.ownsAttributes = false;
         return cursor;
      }
      if (program[irNode.parent].parent.valid() && ownListChainAnchor(program, iterRef, layout, irNode.parent).valid())
         throw std::logic_error("resolveCursors: node " + std::to_string(irNode.legacyId) + " lies deeper below the ChainList " +
                                std::to_string(program[program[irNode.parent].parent].legacyId) +
                                " the reader holds a list cursor of its own over; a cursor there is not generated yet");
      // Pinned by the entry (also when required) or stepped by nobody: borrow the build side's cursor (Delegated).
      setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::None, Ownership::Pinned);
      cursor.delegate = pos.build;
      cursor.delegateNode = pos.inBuild;
      cursor.anchorChain = pos.chain;
      cursor.steps = false;
      cursor.ownsAttributes = false;
      return cursor;
   }
   if (irNode.parent.valid())
      cursor.slotInParent = slotInParent(program, layout, irNode.parent, node);

   if (iter.isRequired(node)) {
      setAxes(cursor, CursorShape::Fixed, CursorSource::EnclosingIterator, Stepping::None, Ownership::Pinned);
      cursor.steps = false;
      cursor.ownsAttributes = false;
   } else if (isNodeRequiredByReferenceIterator(program, iterRef, node)) {
      setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::None, Ownership::Pinned);
      cursor.delegate = findDelegate(program, iterRef, node);
      cursor.delegateNode = program.translate(node, cursor.delegate.owner());
      cursor.steps = false;
      cursor.ownsAttributes = false;
   } else {
      setAxes(cursor, CursorShape::List, CursorSource::ParentSlot, Stepping::Own, Ownership::Private);
      cursor.steps = true;
      cursor.ownsAttributes = true;
   }

   return cursor;
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
IRCursorPlan factDB::ir::resolveCursors(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, HTVMode mode) {
   // Decided by requirement and chain position, not by the layout kind.
   (void) mode;

   const IRTree& tree = program[iterRef.owner()];
   assert(!tree.isComposed && "view trees are resolved by resolveViewCursors");
   IRCursorPlan plan;
   plan.iter = iterRef;
   plan.cursors.reserve(tree.preorder.size());
   for (NodeRef node : tree.preorder)
      plan.cursors.push_back(resolveOne(program, iterRef, layout, node));
   return plan;
}
// ---------------------------------------------------------------------------------------------------
