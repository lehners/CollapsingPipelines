#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include <optional>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// The chain record. Per (tree, node) in IRLayout: the view chain behind a node and who walks it. Per iterator: whether
// it steps the chain itself, and which Persistent cursor owns an upstream chain (IRCursor::ownedChain). Every chain has
// one owner at a time (requireSoleChainOwner).
// ---------------------------------------------------------------------------------------------------
/// Whether view iterator `reader` steps the chain of `chainRoot`, an upstream view's chain root, itself: its cursor on
/// the root's counterpart advances its own position, so whoever reads through it sits at one alternative and must not
/// loop over the chain again. The chain's own view is IRLayout::ChainWalker::OwnTree instead.
inline bool readerStepsChain(const IRResolution& res, IterRef reader, NodeRef chainRoot) {
   const IRProgram& program = res.program();
   if (!reader.valid() || !chainRoot.valid() || !program[reader.owner()].isComposed)
      return false;
   const NodeRef counterpart = program.translate(chainRoot, reader.owner());
   if (!counterpart.valid() || counterpart.owner() == chainRoot.owner())
      return false;
   const std::optional<IRCursor> cursor = res.beforeCursorStrict(reader, counterpart);
   return cursor && cursor->stepping == Stepping::Own;
}
// ---------------------------------------------------------------------------------------------------
/// Whether view iterator `iter` of `tree` closes its single row with its own `done` flag: a chain-backed view (case 2,
/// the iterator does not require its chain root) without Persistent cursors. Not by nulling `lower`, the chain position
/// a downstream view may walk: that would end the views in between early.
inline bool usesDoneSentinel(const IRResolution& res, const IRTree& tree, IterRef iter) {
   if (!res.isChainBacked(tree) || isNodeRequired(res.program(), iter, tree.insertedNode))
      return false;
   for (const IRCursor& cursor : res.viewCursors(iter).cursors)
      if (cursor.shape == CursorShape::Adopted)
         return false;
   return true;
}
/// Whether `ref` wraps a case-2 chain root through a Reference cursor of view iterator `iter`: no `upper.get<>()`
/// exists for it, only its own cursor's `begin<ref>().get<>()`.
inline bool wrapsChainRootViaReference(const IRResolution& res, IterRef iter, NodeRef ref) {
   const IRCursor* c = cursorIn(res.viewCursors(iter), ref);
   return c != nullptr && c->shape == CursorShape::Ref && c->wrapsChainRoot;
}
/// For a node view iterator `iter` does not require: its nearest required ancestor, if that ancestor wraps another
/// view's chain root (IRLayout::wrapsChainRoot) -- else invalid. Below it the position is one chain entry, a complete
/// iterator of the entry's tree, whose get<>() says whether the node is one row or a whole list.
inline NodeRef chainCursorAbove(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   for (NodeRef a = program[ref].parent; a.valid(); a = program[a].parent)
      if (isNodeRequired(program, iter, a))
         return layout.contains(a) && layout.at(a).wrapsChainRoot ? a : NodeRef{};
   return NodeRef{};
}
// ---------------------------------------------------------------------------------------------------
/// The chain a cursor of `node` in view iterator `iter` steps, and how many views up its owner is: hops 0 when the
/// cursor is that view's own chain root (CursorShape::Chain), more when it is a Reference wrapping one further up
/// (riders on the way). nullopt when the cursor steps no chain.
[[nodiscard]] std::optional<WalkedChain> chainSteppedBy(const IRResolution& res, IterRef iter, NodeRef node);
/// IRCursor::ownedChain of Persistent cursor `cur`: the upstream chain its before-node steps, one view further up.
/// Throws where `cur` would copy an upstream Persistent owner: two owners of one chain position.
[[nodiscard]] std::optional<WalkedChain> resolveOwnedChain(const IRResolution& res, const IRCursor& cur);
/// The chain an appendEmptyTreeHTV/insertAsChild chain walk (`walk` in `walkTree`, for messages) has to rewind before
/// it starts: chainSteppedBy from the walk's read iterator. Throws instead of returning nothing -- see the definition.
[[nodiscard]] WalkedChain chainToRewind(const IRResolution& res, IterRef iter, NodeRef node, bool readsIterator, const char* walk, TreeRef walkTree);
/// Throws if a Persistent cursor in one of the `views` view iterators `start`, `start.upper`, ... owns the chain
/// `walked` names: `who`, about to step that chain, would be its second owner.
void requireSoleChainOwner(const IRResolution& res, IterRef start, int views, const WalkedChain& walked, const std::string& who);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
