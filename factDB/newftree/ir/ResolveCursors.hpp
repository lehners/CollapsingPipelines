#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRCursor.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Resolves the cursor of every node of a real (non-composed) tree's iterator: Fixed where `iter` requires the node,
/// Delegated (a borrowed Ref) where a referenced iterator or a chain entry fixes it, an owned List otherwise; below a
/// ChainList, by the node's chain position (IRChainQuery.hpp).
[[nodiscard]] IRCursorPlan resolveCursors(const IRProgram& program, IterRef iter, const LayoutMap& layout, HTVMode mode);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
