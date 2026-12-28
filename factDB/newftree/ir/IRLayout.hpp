#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRRef.hpp"
#include <cstdint>
#include <unordered_map>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Where a node's data physically lives, resolved once per (tree, node) by resolveLayout; emitters read it, never
/// re-derive it.
struct IRLayout {
   enum class Kind : uint8_t {
      OwnedList, ///< this tree stores it: <ListClass><std::tuple<[size,] ius..., childLists...>>
      ViewCursor, ///< IteratorWrapper<Tree::ListType<ref>::Iterator>, a tuple of them when refs > 1
      ViewAlias, ///< a bare alias to another tree's ListType<ref>
      ChainList, ///< ChainList<Hashtable>: a real tree's Index node (LAZY), or a Reference onto one
      NotEmitted, ///< no list type is declared for this node at all
   };

   /// Where the parts of an OwnedList element sit in its std::tuple: an optional leading size slot
   /// (codegen.factorized.sizePerList), then IUs and child lists in the order codegen.factorized.iusFirst says.
   struct Slots {
      bool hasSize = false; ///< when set, the cached subtree size is slot 0
      std::vector<uint32_t> ius; ///< slot per IU, in node.ius order
      std::vector<uint32_t> children; ///< slot per child, in node.children order
   };

   Kind kind = Kind::OwnedList;
   /// ViewCursor and ViewAlias only: the tree whose ListType is named.
   TreeRef typedAgainst;
   /// The node(s) being referenced in `typedAgainst`, more than one only for the tuple form of ViewCursor. For a
   /// Reference that is a ChainList: the Index node it ends at.
   std::vector<NodeRef> refs;
   /// Only meaningful for OwnedList; the other kinds store no tuple of their own.
   Slots slots;
   /// OwnedList only: a bottom insert's list shared by all parent elements with the same join key
   /// (codegen.factorized.shareBottomInsertLists). The slot is a HybridFastDeque: the key's first element owns the
   /// list, every later one references it (ChainingHashTable::finalizeGrouped). Also set in a later tree that spells
   /// the same storage.
   bool sharedPerKey = false;
   /// View trees only: the position is a single row fixed by the merge inputs' iterators -- no cursor of its own, it
   /// forwards through upper/lower, adds nothing to isLast() and no dimension to counting. Pinned by the half's merge
   /// iterator (getTransitiveAvailableNodes), except a hash-chain position (inside the view's own chain, or wrapping a
   /// storage-less chain root) that no iterator walks one row at a time.
   bool pinned = false;
   /// The view's own lower position (its insertedNode) is a hash-chain position (HTV and LAZY): `lower` is a
   /// `HashtableType::Entry*` and the lower tree's iterator is the entry's stored value. A LAZY *real* tree's
   /// inserted Index node is a ChainList instead and never sets this. Read through IRResolution::isChainBacked.
   bool viewChainPosition = false;
   /// View trees: the node aliases another view's chain root and has no storage of its own. Counting must not forward
   /// through such a wrap even where it is pinned.
   bool wrapsChainRoot = false;
   /// View trees: the node is in the chain root's flat run (getChainFlatNodes), i.e. still one tuple inside the chain:
   /// it gets a scalar get<>() and its children are descended into. A node reached through the chain but not chain-flat
   /// gets a list-returning get<>() and stops the recursion.
   bool chainFlat = false;
   /// getTransitiveAvailableNodes(mode): chainFlat's union-find without its Index transparency, so strictly narrower.
   /// It answers "is there a before-tree value to forward" (a scalar get<>()), chainFlat "descend into the children".
   bool transitiveAvailable = false;

   /// Who walks the view chain behind a node one row at a time (chainRoot).
   enum class ChainWalker : uint8_t {
      None, ///< no view chain behind the node
      OwnTree, ///< case 1: the chain root's own tree's iterator (isChainRootRequiredByOwnTree)
      Half, ///< case 1: the merge half the node comes from (its iterator requires it, or its layout pins it)
      Nobody, ///< case 2: a set of alternatives; every reader loops over them itself
   };
   /// View trees under HTV/LAZY: the view chain root the node is, or aliases through single-valued hops
   /// (findWrappedHTVChainRoot), whatever its storage; invalid otherwise. chainLive: isChainLiveFrom this tree.
   NodeRef chainRoot;
   bool chainLive = false;
   ChainWalker chainWalker = ChainWalker::None;
};
// ---------------------------------------------------------------------------------------------------
using LayoutMap = std::unordered_map<NodeRef, IRLayout>;
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
