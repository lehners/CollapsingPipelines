#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits `struct FactorizedTable<N> : public SingleNodeTree<...>` for a base table scan, a leaf of every merge history.
/// Self-contained: a childless node has no merge history, so there is no HTVMode branching and no IRLayout.
void genSingleNodeTree(const ir::IRProgram& program, ir::TreeRef tree, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
