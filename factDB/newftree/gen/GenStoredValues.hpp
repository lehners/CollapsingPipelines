#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits what `codegen.reportTreeSizes` reports for one real tree: `storedIUs`, `storedValues()` (own, shared, entries
/// per walked node) and per supported iterator `positionValues<N>(it)`. Own counts every owned-list entry times its
/// node's IUs, shared what copying the positions its chain entries fix would add. Entries that reach no tuple do not
/// count.
void genStoredValues(const ir::IRProgram& program, const ir::IRResolution& res, ir::TreeRef tree, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
