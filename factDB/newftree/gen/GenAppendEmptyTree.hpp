#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits `struct HandleStorage { ... };`, append's cache (the name is fixed: the pipeline names it): the `fresh` and
/// `firstPass<rank>` flags, the top tree's merging-iterator positions (genIteratorVars for a real top tree, one member
/// per node for a view), and the last-created list handle of every node append fills (insertAsChild fills the lower
/// half's).
void genAppendHandleStorage(const ir::IRProgram& program, const ir::IRResolution& res, ir::TreeRef tree, HTVMode mode, FileWriter& out);
/// Emits `void reserve(...)` for the nodes of `tree` down to Reference and Index nodes: the root by `PBEnum<root>`,
/// every other node through its parent's begun iterator.
void genReserve(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, FileWriter& out);
/// Emits `appendEmptyTree(...)`. `caching=false` is the entry point and returns a fresh HandleStorage with the handle;
/// `caching=true` takes it back and skips re-pushing, per node, what has not changed since (per level of the merge
/// chain where the per-node cache does not apply, HTV/LAZY only).
void genAppendEmptyTree(const ir::IRProgram& program, const ir::IRResolution& res, ir::TreeRef tree, const ir::LayoutMap& layout, bool caching, HTVMode mode, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
