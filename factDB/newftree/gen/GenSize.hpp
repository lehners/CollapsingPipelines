#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits `size_t size() const` for a real tree: the number of flat tuples the factorized relation stands for. A view
/// stores nothing of its own, and a single-node tree inherits size() from SingleNodeTree.
void genSize(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
