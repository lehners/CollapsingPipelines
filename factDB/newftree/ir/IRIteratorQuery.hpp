#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// Requirement and HTV chain-root questions over the IR, shared by the resolvers and emitters.
// ---------------------------------------------------------------------------------------------------
/// Whether `iter` requires `node` itself or through the iterators it references (transitively): a node can be needed
/// only for the referenced iterator's traversal.
[[nodiscard]] bool isNodeRequired(const IRProgram& program, IterRef iter, NodeRef node);
/// The referenced-iterator half of isNodeRequired, in isolation: walks iter's `referenced` chain (never
/// including `iter` itself), true if any link in that chain requires `node`.
[[nodiscard]] bool isNodeRequiredByReferenceIterator(const IRProgram& program, IterRef iter, NodeRef node);
/// Whether `iter` references iterators and none of them requires anything: such a chain still pins the root, which
/// isNodeRequiredByReferenceIterator cannot say.
[[nodiscard]] bool referencedChainRequiresNothing(const IRProgram& program, IterRef iter);
// ---------------------------------------------------------------------------------------------------
/// Whether `ref` is a view's own hash chain: the Index node its merge inserted, whose position lives on the view
/// iterator (`ht`/`lower`/`lowerBegin`). Every other Index node is a per-element ChainList (LAZY), a real tree's own or
/// one a view inherited from a real before-tree. A plain `kind == Index` test means "any chain".
[[nodiscard]] bool isViewChainRoot(const IRProgram& program, NodeRef ref);
/// The view chain root a chain of single-valued aliases from `ref` ends at (possibly `ref` itself), or invalid when it
/// ends anywhere else, including a real tree's ChainList. Follows Reference nodes and Merged nodes with exactly one
/// collected node (a promoted Index node keeps its provenance), any number of hops.
[[nodiscard]] NodeRef findHTVChainRoot(const IRProgram& program, NodeRef ref);
/// Whether `chainRoot`'s chain is still a chain when read from `reading`: every tree on the merge path down to its tree
/// is a view. A real tree on the path materialized it into storage, which findHTVChainRoot's chase skips.
[[nodiscard]] bool isChainLiveFrom(const IRProgram& program, TreeRef reading, NodeRef chainRoot);
/// The view chain root `ref` aliases in view `tree`, by the two routes resolveView picks an alias by: `ref`'s `named`
/// node (itself inside a referenced subtree or without collected nodes, else its first collected node), or its
/// counterpart in a half (translate). Provenance only: callers combine it with hasOwnStorage.
[[nodiscard]] NodeRef findWrappedHTVChainRoot(const IRProgram& program, const IRTree& tree, NodeRef ref, bool isReferencedSubtree);
/// Whether `ref` has storage of its own (a cursor a child can chain `.inner` through): walks the merge chain down,
/// by `translate` (`owningHalf` can name a half `translate` cannot resolve), until a real tree (yes) or a view where
/// the node is chain-flat (no).
[[nodiscard]] bool hasOwnStorage(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode);
/// Whether the Index node `indexNode` is case 1: required by its own tree's (first) iterator, whose operator++ walks
/// the chain once per alternative -- no cursor of its own, and a caller already looping per alternative must not loop
/// again. Case 2: nothing walks it; it gets a ChainRoot cursor and every reader loops over the alternatives itself.
[[nodiscard]] bool isChainRootRequiredByOwnTree(const IRProgram& program, NodeRef indexNode);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
