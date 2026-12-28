#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRRef.hpp"
#include <optional>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// The cursor axes, for real-tree and view-tree cursors alike: shape, source, stepping, ownership and deferral.
// ---------------------------------------------------------------------------------------------------
/// Which emitted form one node's `Iterate<N>` takes.
enum class CursorShape : uint8_t {
   List, ///< ListCursor<ListType<N>>
   Fixed, ///< FixedCursor<Owner>
   Ref, ///< RefCursor<Inner>
   Chain, ///< HTV chain root: ChainCursor<Iter> (templates/NodeCursor.hpp), derived struct by GenViewCursor.cpp's emitChainRoot
   Adopted, ///< no struct: a by-value member typed as another tree's own Iterate<M>, stepped by this iterator
   None, ///< no cursor; `deferred` says whether that is correct or postponed
};
/// Where the position this cursor reads comes from.
enum class CursorSource : uint8_t { ParentSlot,
                                    EnclosingIterator,
                                    OtherTreeCursor,
                                    None };
/// Whether and how the cursor advances. Orthogonal to shape: Fixed takes both None and Sentinel.
enum class Stepping : uint8_t {
   None,
   Own, ///< advances its own position
   Sentinel, ///< a derived nullptr-sentinel operator++/isLast over a position it does not own (LowerRoot)
   Forwarded, ///< steps exactly when the cursor it wraps does
};
/// Who may move the position this cursor reads. The question is ownership, not stepping: an HTV chain position
/// lives on the enclosing view iterator, so several cursors can reach it and only one may move it.
enum class Ownership : uint8_t {
   Private, ///< the position lives inside this cursor
   Owner, ///< the position lives elsewhere (the enclosing iterator) and this cursor moves it
   Rider, ///< the position lives elsewhere and someone else moves it: a Reference wrapping an HTV chain root, which
   ///< holds that root's `Iterate<N>Rider` (`ChainCursor<const Iter>`), so neither it nor a RefCursor around it can step
   Pinned, ///< the position lives elsewhere and no cursor moves it
};
/// Why a live node has CursorShape::None. `No` means the absence is correct, not postponed.
enum class Deferred : uint8_t {
   No,
   FreshNoSlots, ///< a genuinely fresh view node: its constructor's slot arithmetic is not derivable yet
   NestedComposed, ///< inside a composed subtree (below a promoted view chain root or an Index node)
   LowerChainWrap, ///< lacks own storage, wraps an HTV chain root, reachable only from the lower side
};
// ---------------------------------------------------------------------------------------------------
/// How a real tree's Ref below a ChainList (LAZY) builds the build side's cursor it wraps from its own parent cursor:
/// the anchor's current entry stores the build-side iterator, which has a cursor for the node. Only a view needs these
/// constructors; the real tree reads such nodes through the anchor's `get<>`.
enum class ChainRefCtor : uint8_t {
   None, ///< nothing can construct it; legal unless a view wraps it (IRResolution::viewCursors refuses that)
   FromAnchorEntry, ///< the parent is the anchor: its element, the entry, holds the whole iterator
   FromParentInner, ///< the parent is a Ref below the same anchor wrapping the build side's parent cursor (`parent.inner`)
   FromAncestorEntry, ///< the parent is a Ref below the same anchor and keeps the iterator it was built in (`entry`)
};
// ---------------------------------------------------------------------------------------------------
/// The view whose HTV chain a view cursor steps: that view's chain root cursor (CursorShape::Chain) is the chain's
/// owner, reached `hops` views up through `upper`. The chain position lives in that view's `lower`.
struct WalkedChain {
   TreeRef chainTree; ///< the view whose `lower` is stepped
   IterRef chainIter; ///< that view's iterator holding the chain position
   NodeRef chainRoot; ///< that view's chain root: its `Iterate<N>` is the chain's owner cursor
   int hops = 0; ///< number of views up: the member path is `upper` repeated `hops` times
};
// ---------------------------------------------------------------------------------------------------
/// One node's cursor within one iterator: which runtime shape (templates/NodeCursor.hpp) its `Iterate<N>` takes and how
/// it is built. Resolved once, only read by the emitters. A real tree's Index node is an ordinary List cursor over its
/// ChainList; a view's chain position is shared, so who may move it is in the type (Ownership).
struct IRCursor {
   // Real-tree cursors (shape/source/stepping/ownership): List/ParentSlot/Own/Private walks its own list;
   // Fixed/EnclosingIterator/None/Pinned reads the owning iterator's position; Ref/OtherTreeCursor/None/Pinned
   // ("Delegated") borrows another iterator's cursor.
   CursorShape shape = CursorShape::List;
   CursorSource source = CursorSource::ParentSlot;
   Stepping stepping = Stepping::Own;
   Ownership ownership = Ownership::Private;
   Deferred deferred = Deferred::No;

   NodeRef node, parent; ///< parent invalid at the iterator's root
   IterRef owner; ///< the FactorizedIterator this cursor is nested in

   /// Ref ("Delegated") only: the borrowed iterator and the node over there, found by IRProgram::translate. It can lie
   /// in another tree (below an Index node), so the emitter always tree-qualifies its name.
   IterRef delegate;
   NodeRef delegateNode;
   /// [LAZY] For a Ref below a ChainList (delegate = the chain's build-side iterator): the anchor ChainList whose
   /// current entry holds its position (IRChainQuery.hpp's chainPosition). Invalid for every other cursor.
   NodeRef anchorChain;
   /// [LAZY] How a Ref below a ChainList is built (ChainRefCtor), set by IRResolution::realCursors.
   ChainRefCtor chainCtor = ChainRefCtor::None;

   /// The node's slot in its parent's element. Unset where the parent has none (below a ChainList); not 0 by default,
   /// since 0 is a valid slot (the cached size) and an unset read must fail.
   std::optional<uint32_t> slotInParent;

   /// What the struct is emitted as.
   bool steps = true;
   bool ownsAttributes = true; ///< get<Attr>() reads its own tuple, vs forwards

   // ------------------------------------------------------------------------------------------------
   // View cursor kinds as comments name them: ForwardWhole/LowerRoot (Fixed, without/with a Sentinel), Persistent
   // (Adopted: a member of the before-tree's Iterate<M>), Reference (Ref over the before-tree's Iterate<M>), ChainRoot
   // (Chain: the view's chain root when its iterator does not require it), Fresh/NestedComposed/LowerChainWrap (None,
   // deferred).
   bool isUpperTree = false; ///< whether the node is in the upper half (ForwardWhole, Persistent, Reference)

   /// Persistent/Reference only: the before-tree's iterator (topIter or lowerIter) and the node's naming identity there
   /// (IRLayout::refs.front()), which spells `Iterate<M>`, `iter<M>` and `begin<M>()`.
   IterRef beforeIter;
   NodeRef beforeNode;

   /// The navigation identity: the same node in `beforeIter`'s own tree (translate), for looking up what that tree
   /// resolved. `beforeNode` cannot: inside a Reference subtree it names this tree's own node, which matches no cursor
   /// there. Invariant: `!valid() || owner() == beforeIter.owner()`.
   NodeRef beforeNodeInTree;

   /// Reference only: the node wraps another view's chain root and has no storage of its own. Its children are then
   /// built from `iter_.upper`/`iter_.lower`, not from `parent.inner`, which is the chain root's cursor and takes the
   /// enclosing iterator.
   bool wrapsChainRoot = false;

   /// Persistent only: the upstream view chain this cursor owns, holding that view's own `Iterate<N>` and starting at
   /// the chain's head. Set by IRResolution::viewCursors (IRChainRecord.hpp's resolveOwnedChain).
   std::optional<WalkedChain> ownedChain;
};
// ---------------------------------------------------------------------------------------------------
struct IRCursorPlan {
   IterRef iter;
   std::vector<IRCursor> cursors; ///< preorder, parent before child
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
