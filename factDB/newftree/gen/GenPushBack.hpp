#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits the `PBEnum<N>` tag and, where the node owns its storage, the `push_back` function, for every node of a real
/// tree. A node below a Reference is an earlier tree's storage and gets only its enum.
void genPushBack(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
/// Emits the `PBEnum<N>` tag for every node of a view, with a placeholder comment where a real tree has push_back:
/// a view stores nothing. Same walk as genPushBack.
void genViewPushBack(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
