#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRCursor.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Resolves the cursor of every node of a view (composed) tree's iterator -- the sibling of resolveCursors, filling the
/// same IRCursor by its own classification (IRCursor.hpp). `iter`'s tree must be composed.
[[nodiscard]] IRCursorPlan resolveViewCursors(const IRProgram& program, IterRef iter, const LayoutMap& layout);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
