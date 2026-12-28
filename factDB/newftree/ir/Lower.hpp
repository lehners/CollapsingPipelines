#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRProgram.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
class FTree;
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Lower `root` and everything it was merged from into IR. Pure translation: no layout or cursor resolution. The HTV
/// mode setting is read only for IRIterator::fixed. Inputs are lowered before the tree that merges them.
[[nodiscard]] IRProgram lower(const FTree& root);

/// Adds `root` (and its inputs) to an existing program, skipping trees already lowered. Lets several plan
/// roots share one arena, which is how codegen walks them.
TreeRef lowerInto(IRProgram& program, const FTree& root);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
