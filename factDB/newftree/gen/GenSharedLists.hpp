#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// For a bottom insert's tree whose inserted node is shared per join key (IRLayout::sharedPerKey):
/// `bindSharedList(member, head)`, which the BI hashtable's grouping pass calls per build entry
/// (ChainingHashTable::finalizeGrouped). Emits nothing for any other tree.
void genSharedLists(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
