#include "factDB/newftree/gen/GenSharedLists.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/newftree/ir/VerifyEnabled.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <iostream>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
/// `[ir.sharedLists]`: the bottom inserts' trees emitted and how many of them share their inserted node's list per key.
/// With codegen.factorized.shareBottomInsertLists on the two are equal. Same gate as the other `[ir.*]` counters:
/// FACTDB_IR_VERIFY, silent unless it ran, one line at exit, no effect on generated output.
struct SharedListStats {
   size_t bottomInserts = 0, shared = 0;
   ~SharedListStats() {
      if (bottomInserts != 0)
         std::cout << "[ir.sharedLists] bottom inserts: " << bottomInserts << ", shared: " << shared << std::endl;
   }
};
SharedListStats sharedListStats;
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genSharedLists(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const bool shared = tree.insertedNode.valid() && layout.at(tree.insertedNode).sharedPerKey;
   if (tree.bottomInsert && verifyEnabled()) {
      ++sharedListStats.bottomInserts;
      sharedListStats.shared += shared;
   }
   if (!shared)
      return;
   const IRNode& parent = program[tree.lastMergedNode];
   const uint32_t slot = childSlot(program, layout, tree.lastMergedNode, tree.insertedNode);

   // The hashtable stores the parent element per build entry: a key's first entry keeps its element's own list, every
   // later one references that list.
   out << fw::fmt("void bindSharedList(const PinnedCursor<{0}>& member, const PinnedCursor<{0}>* head) {{", listTypeName(parent)) << fw::endl()
       << "if (head != nullptr)" << fw::endl()
       << fw::fmt("std::get<{0}>(*member).reference(std::get<{0}>(**head));", slot) << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
