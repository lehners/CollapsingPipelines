#pragma once
#include <optional>
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
// Throughout this header, a "required" node means one the iterator keeps a position of its own for
// (ir::hasOwnPosition): required, and not pinned by a chain entry. Without ChainLists (NONE, HTV) that is exactly
// isNodeRequired; under LAZY a required node each chain entry pins is read through the entry instead.
// ---------------------------------------------------------------------------------------------------
/// Emits the `CursorOf<Pinned, ListType<N>> iter<N> = {};` members of one iterator: the root and every required node.
/// With `prefix` they are `<prefix>::ListType<N>::Iterator` instead, as append's HandleStorage declares them against
/// the top tree; `handleStorageTree` then names that HandleStorage's tree (recorded for declcheck).
void genIteratorVars(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FWContainer prefix, FileWriter& out,
                     std::optional<uint32_t> handleStorageTree = std::nullopt);
// ---------------------------------------------------------------------------------------------------
/// Emits the two member-init-list constructors (from a root handle, and copy); none for a referencing iterator, which
/// is built by genFromReferencedIterator.
void genConstructor(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `static FactorizedIterator<N> fromReferencedIterator(const FactorizedIterator<M>& r)`, emitted
/// only when this iterator references another one of the same tree.
void genFromReferencedIterator(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `static FactorizedIterator<N> fromHandleStorage(const HandleStorage& hs)` (not for a referencing iterator, an
/// unmerged tree, or when the iterator does not require the root): a required node's cursor from `hs.handle<N>` where
/// the HandleStorage declares one, else begun from its parent.
void genFromHandleStorage(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits the `static FactorizedIterator<N> begin(Tree& t, size_t offset=0)` factory, skipped for a
/// referencing iterator (mirrors genConstructor).
void genBegin(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `bool isLast() const` / `bool isAnyLast() const`, folded over every node the iterator requires.
void genIsLast(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `auto getiter<N>() const` / `auto& getiter<N>Ref() const` for the root and every required node.
void genGetIteratorVariable(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `operator++`/`increment(size_t& rootIncs)`: a mixed-radix counter over the nodes this iterator walks itself
/// (its required nodes minus what a referenced iterator fixes).
void genIncrement(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `bool operator==`/`bool operator!=`, folded over every node the iterator requires.
void genEquality(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `bool isOtherRoot(const FactorizedIterator<N>& other)`, only when a referenced iterator fixes the root.
void genIsOtherRoot(const ir::IRProgram& program, ir::IterRef iter, FileWriter& out);
/// Emits `bool isSubtreeEmpty() const` over every required non-leaf node with a child of no position of its own, where
/// only the cached size slot tells whether that subtree is empty.
void genIsSubtreeEmpty(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `static void clearCachedIteratedTupleSize(Tree& fti)`, zeroing every required node's cached
/// subtree-size slot. Empty body when `codegen.cacheCountStar` is off (nothing was ever cached).
void genClearCachedIteratedTupleSize(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `size_t iteratedTupleSize(bool useCache=true) const`: the flat tuples below the current position. Walks every
/// child, required or not (an unrequired subtree still multiplies in, through a local loop variable). The size-slot
/// cache is read and written with relaxed atomics: the final count's threads fill a shared build-side tree concurrently.
void genIteratedTupleSize(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, const ir::IRResolution& res, FileWriter& out);
/// Emits `static std::pair<size_t, std::vector<size_t>> iterableSize(Tree& tbl)`: the number of positions this
/// iterator can take, plus `bounds` (cumulative counts per 50-row chunk of the root list) for genBeginAt.
void genIterableSize(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `static FactorizedIterator<N> beginAt(Tree& t, size_t idx, const std::vector<size_t>& bounds)`: the position
/// `idx` steps into the enumeration, scaling each level's offset by the positions below it. Not for a referencing
/// iterator.
void genBeginAt(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, FileWriter& out);
/// The list `child` begins from in `iter`, reading its parent's position through `prefix` (e.g. "iterator."): its
/// slot in the parent's element, or below a LAZY ChainList the build side's list in the current entry; nop when the
/// chain entry pins `child` (no list of its own here).
FWContainer childListExpr(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, ir::NodeRef parent, ir::NodeRef child, const char* prefix);
/// Emits `using reference = std::tuple<const T1, const T2, ...>;`, one entry per `iter.iteratedIUs`, in
/// that order -- the type `genDereference`'s `operator*()` returns.
void genReferenceTypedef(const ir::IRProgram& program, ir::IterRef iter, FileWriter& out);
/// Emits the `template <Attribute> auto& get() const` overloads: one per required node's IUs, plus one per unrequired
/// child returning its list. Reads `*iter<N>` directly; getiter<N>() exists for callers outside the struct.
void genDereferenceAllAccessible(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, const ir::IRResolution& res, FileWriter& out);
/// Emits `reference operator*() const`: one local per iterated IU through get<>(), returned as `reference`.
void genDereference(const ir::IRProgram& program, ir::IterRef iter, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
/// Emits `template <bool Pinned> struct FactorizedIterator<N>T { ... };` for every iterator of `tree`, with its aliases
/// `FactorizedIterator<N>` and `PinnedIterator<N>`.
void genIteratorStruct(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, const ir::IRResolution& res, HTVMode mode, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
