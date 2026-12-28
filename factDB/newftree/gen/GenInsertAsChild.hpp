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
/// Emits `struct InsertHandleStorage` and `createHandleStorage()`: one map per node from the inserted node down (not
/// across a Reference), from the pivots of its own and its ancestors' collected nodes to the list handle created for
/// them, so an element already inserted is not inserted again. genInsertAsChild must build the identical key tuple.
void genInsertHandleStorage(const ir::IRProgram& program, ir::TreeRef tree, FileWriter& out);
/// Emits `insertAsChild(parent0, toInsert[, hs])`, inserting everything reachable through non-Reference children;
/// both `caching` values are needed, as for appendEmptyTree. A node caches only if it has a non-Reference child.
void genInsertAsChild(const ir::IRProgram& program, const ir::IRResolution& res, ir::TreeRef tree, const ir::LayoutMap& layout, bool caching, HTVMode mode, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
