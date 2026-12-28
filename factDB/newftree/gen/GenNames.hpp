#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRTree.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Names shared by every emitter that spells a tree's class name or a tree-qualified IU tag; a file that
/// includes this header must not define its own.
// ---------------------------------------------------------------------------------------------------
/// A generated tree's class name: `FactorizedTable<rootId>`.
inline FWContainer treeName(const ir::IRTree& tree) { return fw::fmt("FactorizedTable{}", tree.legacyRootId); }
// ---------------------------------------------------------------------------------------------------
/// An IU tag qualified by a tree's class name: `FactorizedTable<N>::<iu>`, where N is the tree read (`get<>()`) or
/// written (`push_back`). A wrong N does not compile: accessors are overloaded per `PBEnum<M>`. Inside
/// `if constexpr (Attribute == ...)` use pbEnumMember, since there a wrong enum compares silently.
inline FWContainer pbEnumValue(const ir::IRTree& tree, const IU& iu) { return fw::fmt("{}::{}", treeName(tree), iu); }
// ---------------------------------------------------------------------------------------------------
/// A node's list type, `ListType<N>`.
inline FWContainer listTypeName(const ir::IRNode& node) { return fw::fmt("ListType{}", node.legacyId); }
/// A node's iterator member, `iter<N>`.
inline FWContainer iteratorVar(const ir::IRNode& node) { return fw::fmt("iter{}", node.legacyId); }
/// An iterator's class name, `FactorizedIterator<N>`.
inline FWContainer iteratorName(const ir::IRIterator& iter) { return fw::fmt("FactorizedIterator{}", iter.legacyId); }
/// Whether a tree emits its iterators as `template <bool Pinned> struct FactorizedIterator<N>T` (GenIterator.cpp), with
/// `FactorizedIterator<N>` the instance that scans and `PinnedIterator<N>` the one a hashtable stores: a real tree's,
/// not a single-node tree's (GenSingleNodeTree.cpp, its iterator holds a plain pointer already) or a view's (GenView.cpp).
inline bool hasPinnedIterators(const ir::IRProgram& program, const ir::IRTree& tree) { return !tree.isComposed && !program[tree.root].children.empty(); }
/// Inside that template, its own name (the injected class name, which names the current instance): `FactorizedIterator<N>T`.
inline FWContainer iteratorTemplateName(const ir::IRIterator& iter) { return fw::fmt("FactorizedIterator{}T", iter.legacyId); }
/// The iterator type a hashtable value holds for `iter`, a TopInsert's build iterator: `PinnedIterator<N>` where the tree
/// has one (hasPinnedIterators), else the iterator itself. Every emitter that stores or reads such a value names it so.
inline FWContainer storedIteratorName(const ir::IRProgram& program, ir::IterRef iter) {
   const ir::IRIterator& it = program[iter];
   return hasPinnedIterators(program, program[iter.owner()]) ? fw::fmt("PinnedIterator{}", it.legacyId) : iteratorName(it);
}
/// The type a merged tree reads its lower iterator as: the stored instance where a TopInsert merged it, i.e. where the
/// lower iterator is the join's hashtable value (IRTree::lowerIsHashtableValue), else the iterator itself -- a view
/// built by a BottomInsert merge (the FTree test fixtures build such) reads the lower tree directly.
inline FWContainer lowerIteratorName(const ir::IRProgram& program, const ir::IRTree& tree) {
   return tree.lowerIsHashtableValue ? storedIteratorName(program, tree.lowerIter) : iteratorName(program[tree.lowerIter]);
}
/// A node's IU enum, `PBEnum<N>`.
inline FWContainer pbEnum(const ir::IRNode& node) { return fw::fmt("PBEnum{}", node.legacyId); }
/// An IU tag qualified by the node's own enum, `PBEnum<N>::<iu>`: the explicit form `if constexpr (Attribute == …)`
/// needs (see pbEnumValue).
inline FWContainer pbEnumMember(const ir::IRNode& node, const IU& iu) { return fw::fmt("PBEnum{}::{}", node.legacyId, iu); }
// ---------------------------------------------------------------------------------------------------
/// The hashtable type an Index node's ChainList is keyed on (GenListTypes.cpp's emitChainList): one per node,
/// since a tree can hold several index-backed nodes.
inline FWContainer hashtableTypeName(const ir::IRNode& node) { return fw::fmt("Hashtable{}", node.legacyId); }
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
