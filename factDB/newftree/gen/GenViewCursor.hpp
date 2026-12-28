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
/// Emits one `struct Iterate<N>` per node of a view iterator, as resolveViewCursors resolved it; Persistent cursors
/// get no struct (their type is the before-tree's Iterate<M>, GenView.cpp declares them). Call it at the end of the
/// iterator's body: the structs forward through members declared before.
void genViewCursors(const ir::IRProgram& program, ir::IterRef iter, const ir::IRResolution& res, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
