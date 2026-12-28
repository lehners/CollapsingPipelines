#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Resolves the storage of every node of `tree`; `mode` is explicit since the modes store the same node differently.
/// The only shape it refuses (std::logic_error) is an Index node in a view under NONE, which mergeTrees never builds.
[[nodiscard]] LayoutMap resolveLayout(const IRProgram& program, TreeRef tree, HTVMode mode);
/// Slot assignment for an OwnedList element tuple (see IRLayout::Slots).
[[nodiscard]] IRLayout::Slots resolveSlots(const IRNode& node);
/// The slot `child` occupies in `parent`'s element tuple. Both must be nodes of the tree `layout` belongs to (reach a
/// before-tree node by translate, not IRLayout::refs). Throws when there is none: a ChainList parent, or not a child.
[[nodiscard]] uint32_t childSlot(const IRProgram& program, const LayoutMap& layout, NodeRef parent, NodeRef child);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
