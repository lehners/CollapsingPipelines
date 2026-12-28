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
/// Emits `struct Iterate<N>` for every node of a real tree's iterator, by its resolved shape: List -> ListCursor, Fixed
/// -> FixedCursor, Ref -> RefCursor over the delegate's Iterate<M>. Each struct static_asserts its cursor concept inside
/// a member body, since an uninstantiated nested template would otherwise never be checked.
void genCursors(const ir::IRProgram& program, ir::IterRef iter, const ir::LayoutMap& layout, const ir::IRResolution& res, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
