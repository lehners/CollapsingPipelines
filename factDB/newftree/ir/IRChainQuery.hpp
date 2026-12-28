#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// LAZY ChainLists of a real tree: an Index node or a Reference onto one, one entry per position of the chain's
// build-side iterator. A reader borrows the build side's cursor for a node the entry pins, and owns a cursor over the
// node's list where only the reader steps it. A node is reached through its anchor, the nearest ChainList above it
// whose entries the reader walks itself (the outermost one, or an inner one it owns).
// ---------------------------------------------------------------------------------------------------
/// The Index node whose hash chain `node`'s storage is: `node` itself when it is a real tree's Index node, the
/// Index node a Reference onto that chain ends at (IRLayout::refs, ResolveLayout.cpp's referencedChainList), or
/// invalid when `node` is not a ChainList.
inline NodeRef chainIndexNode(const IRProgram& program, const LayoutMap& layout, NodeRef node) {
   const IRLayout& l = layout.at(node);
   if (l.kind != IRLayout::Kind::ChainList)
      return {};
   return program[node].kind == IRNode::Kind::Index ? node : l.refs.front();
}
// ---------------------------------------------------------------------------------------------------
/// Whether the build-side iterator `build` fixes `inBuild` per position, i.e. per entry of a chain storing it: a node
/// it steps itself or one its flat set holds (IRIterator::fixed). Answers every "does the entry fix it" question below.
inline bool fixedByBuild(const IRProgram& program, IterRef build, NodeRef inBuild) {
   return inBuild.valid() && (program[build].isRequired(inBuild) || program[build].isFixed(inBuild));
}
// ---------------------------------------------------------------------------------------------------
/// Where a node below a ChainList lives for a reading iterator: the node's anchor (the nearest ChainList strictly
/// above it whose entries the reader walks, see above), that chain's Index node and build-side iterator, and the
/// node's counterpart in the build side's tree.
struct ChainPosition {
   NodeRef chain; ///< the anchor, in the node's own tree
   NodeRef head; ///< its Index node (chainIndexNode)
   IterRef build; ///< the Index node's indexIter, whose value each chain entry stores
   NodeRef inBuild; ///< the node, translated into the build side's tree
   [[nodiscard]] bool valid() const { return chain.valid(); }
};
// ---------------------------------------------------------------------------------------------------
/// The ChainPosition of `node` for the reading iterator `iter`, invalid when no ChainList lies above it. Walks the
/// ChainLists above `node` from the outermost inwards; one becomes the anchor when `iter` steps it although the
/// current anchor's build-side iterator does not.
inline ChainPosition chainPosition(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   std::vector<NodeRef> chains; // innermost first
   for (NodeRef up = program[node].parent; up.valid(); up = program[up].parent)
      if (layout.at(up).kind == IRLayout::Kind::ChainList)
         chains.push_back(up);
   ChainPosition pos;
   for (auto it = chains.rbegin(); it != chains.rend(); ++it) {
      if (pos.valid()) {
         const NodeRef inBuild = program.translate(*it, pos.build.owner());
         if (!isNodeRequired(program, iter, *it) || fixedByBuild(program, pos.build, inBuild))
            continue;
      }
      pos.chain = *it;
      pos.head = chainIndexNode(program, layout, pos.chain);
      pos.build = program[pos.head].indexIter;
   }
   if (pos.valid())
      pos.inBuild = program.translate(node, pos.build.owner());
   return pos;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `iter` steps `node` itself although it lies below a ChainList whose build-side iterator does not: the
/// anchor's entry then holds the node's whole list, and `iter` owns a cursor over it.
inline bool ownsBelowChain(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   const ChainPosition pos = chainPosition(program, iter, layout, node);
   return pos.valid() && isNodeRequired(program, iter, node) && !fixedByBuild(program, pos.build, pos.inBuild);
}
// ---------------------------------------------------------------------------------------------------
/// Whether each entry of `node`'s anchor pins it: the build-side iterator the entry stores fixes the node, so from the
/// reader it is one fixed position per entry, however `iter` requires it (fixedByBuild).
inline bool pinnedByEntry(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   const ChainPosition pos = chainPosition(program, iter, layout, node);
   return pos.valid() && fixedByBuild(program, pos.build, pos.inBuild);
}
// ---------------------------------------------------------------------------------------------------
/// Whether `iter` keeps a position of its own for `node` (an iter<N> it begins, steps and compares): it requires the
/// node and no chain entry pins it already. A required node an entry pins is read through the entry, like any node
/// below a ChainList that `iter` does not step itself.
inline bool hasOwnPosition(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef node) {
   return isNodeRequired(program, iter, node) && !pinnedByEntry(program, iter, layout, node);
}
// ---------------------------------------------------------------------------------------------------
/// The nodes below `ref` (a ChainList, or a node below one) that `iter` keeps a position of its own for, in preorder:
/// its owned children, and through each child an entry pins, the owned nodes below it (their lists are in the pinned
/// element, so they count and position like children of `ref`). Below a chain hasOwnPosition equals ownsBelowChain.
inline void collectOwnedBelow(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, std::vector<NodeRef>& out) {
   for (NodeRef child : program[ref].children) {
      if (hasOwnPosition(program, iter, layout, child))
         out.push_back(child);
      else if (pinnedByEntry(program, iter, layout, child))
         collectOwnedBelow(program, iter, layout, child, out);
   }
}
inline std::vector<NodeRef> ownedChainChildren(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef chain) {
   std::vector<NodeRef> owned;
   collectOwnedBelow(program, iter, layout, chain, owned);
   return owned;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `ref` has a position of its own in `iter`, or is pinned by each chain entry with such a node below it: the
/// emitters walk through a pinned node (emitting nothing for it) to reach an owned node below it.
inline bool reachesOwnPosition(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   return hasOwnPosition(program, iter, layout, ref) || (pinnedByEntry(program, iter, layout, ref) && !ownedChainChildren(program, iter, layout, ref).empty());
}
// ---------------------------------------------------------------------------------------------------
/// Whether the positions of the owned node `child` in one list are not just the list's length: an inner ChainList
/// whose entries own children of their own, or an owned plain node whose elements do, contributes the sum of their
/// positions.
inline bool hasWeightedPositions(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef child) {
   return !ownedChainChildren(program, iter, layout, child).empty();
}
// ---------------------------------------------------------------------------------------------------
/// Whether some child of `ref` has no position of its own in `iter` (not required, or pinned by a chain entry): where
/// a subtree count has to read the cached size slot, since such a child has no iter<N> to ask.
inline bool hasChildWithoutOwnPosition(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   for (NodeRef child : program[ref].children)
      if (!hasOwnPosition(program, iter, layout, child))
         return true;
   return false;
}
inline bool hasChildWithOwnPosition(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   for (NodeRef child : program[ref].children)
      if (hasOwnPosition(program, iter, layout, child))
         return true;
   return false;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `iter` can memoize the count below `ref` in `ref`'s element's slot 0: `ref` has a position and children,
/// none of them with a position, since the count would depend on it. For a positioned ChainList the slot is its
/// hashtable value's size slot.
inline bool cachesSubtreeCount(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   return hasOwnPosition(program, iter, layout, ref) && hasChildWithoutOwnPosition(program, iter, layout, ref) && !hasChildWithOwnPosition(program, iter, layout, ref);
}
// ---------------------------------------------------------------------------------------------------
/// Whether one entry of the owned, inner ChainList `chain` stands for the product over `chain`'s children, each a whole
/// list: the entry's build-side iterator is rooted at `chain`'s counterpart and fixes it, but none of its children,
/// which are exactly `chain`'s.
inline bool entryTuplesFactorize(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef chain) {
   const IterRef build = program[chainIndexNode(program, layout, chain)].indexIter;
   const NodeRef root = program[build.owner()].root;
   if (program[chain].isLeaf() || program.translate(chain, build.owner()) != root || !fixedByBuild(program, build, root) ||
       program[root].children.size() != program[chain].children.size())
      return false;
   for (NodeRef child : program[chain].children) {
      const ChainPosition pos = chainPosition(program, iter, layout, child);
      if (pos.chain != chain || pos.build != build || !pos.inBuild.valid() || program[pos.inBuild].parent != root || fixedByBuild(program, build, pos.inBuild))
         return false;
   }
   return true;
}
// ---------------------------------------------------------------------------------------------------
/// Whether the iterators `iter` references pin `node`, so `iter`'s operator++ does not step it: a node that reference
/// chain requires, or the root when the chain requires nothing (see referencedChainRequiresNothing).
inline bool isFixedForIncrement(const IRProgram& program, IterRef iter, NodeRef node) {
   if (isNodeRequiredByReferenceIterator(program, iter, node))
      return true;
   return referencedChainRequiresNothing(program, iter) && node == program[iter.owner()].root;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
