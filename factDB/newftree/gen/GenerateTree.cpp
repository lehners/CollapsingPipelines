#include "factDB/newftree/gen/GenerateTree.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/gen/GenAppendEmptyTree.hpp"
#include "factDB/newftree/gen/GenInsertAsChild.hpp"
#include "factDB/newftree/gen/GenIterator.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/gen/GenPushBack.hpp"
#include "factDB/newftree/gen/GenSharedLists.hpp"
#include "factDB/newftree/gen/GenSingleNodeTree.hpp"
#include "factDB/newftree/gen/GenSize.hpp"
#include "factDB/newftree/gen/GenStoredValues.hpp"
#include "factDB/newftree/gen/GenView.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRGraphviz.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/newftree/ir/Lower.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <cassert>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
void emitTree(const IRProgram& program, TreeRef ref, HTVMode mode, const IRResolution& res, FileWriter& out) {
   const IRTree& tree = program[ref];

   // Single-node trees emit everything themselves, including a `: public SingleNodeTree<...>` base clause.
   if (program[tree.root].children.empty()) {
      genSingleNodeTree(program, ref, out);
      return;
   }

   out << fw::fmt("struct FactorizedTable{} {{", tree.legacyRootId) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   printGraphviz(program, ref, out);
   out << "*/" << fw::verbosity(true) << fw::endl();

   const LayoutMap& layout = res.layout(ref);
   genListTypes(program, ref, layout, res, out);
   // a view stores nothing of its own, so it has no size()
   if (!tree.isComposed) {
      out << fw::fmt("{} cl;", fw::fmt("ListType{}", program[tree.root].legacyId)) << fw::endl();
      genSharedLists(program, ref, layout, out);
      genSize(program, ref, layout, out);
      if (SettingBase::getSetting<bool>("codegen.reportTreeSizes")->get())
         genStoredValues(program, res, ref, out);
      genPushBack(program, ref, layout, out);
      // Only if both merge halves' iterators iterate something: otherwise the right tree is composed and
      // appendEmptyTree would generate code that doesn't compile.
      if (tree.wasMerged && !program[tree.topIter].iteratedIUs.empty() && !program[tree.lowerIter].iteratedIUs.empty()) {
         genAppendHandleStorage(program, res, ref, mode, out);
         genReserve(program, ref, layout, out);
         genAppendEmptyTree(program, res, ref, layout, true, mode, out);
         genAppendEmptyTree(program, res, ref, layout, false, mode, out);
         genInsertHandleStorage(program, ref, out);
         genInsertAsChild(program, res, ref, layout, true, mode, out);
         genInsertAsChild(program, res, ref, layout, false, mode, out);
      }
      genIteratorStruct(program, ref, layout, res, mode, out);
   } else {
      genViewPushBack(program, ref, layout, out);
      genViewIteratorStruct(program, ref, layout, mode, res, out);
   }

   out << "};" << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genStruct(const IRProgram& program, TreeRef ref, FileWriter& out,
                            std::unordered_set<uint32_t>& generatedTrees, HTVMode mode, const IRResolution& res) {
   if (!ref.valid() || !generatedTrees.insert(ref.idx).second)
      return;

   // inputs first: a merged tree's struct names the types its inputs declare
   const IRTree& tree = program[ref];
   if (tree.wasMerged) {
      genStruct(program, tree.topTree, out, generatedTrees, mode, res);
      genStruct(program, tree.lowerTree, out, generatedTrees, mode, res);
   }
   emitTree(program, ref, mode, res, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genStruct(EmitState& state, const FTree& tree, FileWriter& out) {
   // lowerInto is idempotent per FTree: a tree reached again through another root keeps its TreeRef.
   const TreeRef ref = lowerInto(state.program, tree);
   if (!state.res)
      state.res.emplace(state.program, state.mode);
   genStruct(state.program, ref, out, state.generated, state.mode, *state.res);
}
// ---------------------------------------------------------------------------------------------------
// ---------------------------------------------------------------------------------------------------
std::unordered_set<const FIterator*> factDB::gen::pinnedBuilds(const IRProgram& program) {
   std::unordered_set<const FIterator*> builds;
   for (const IRTree& tree : program.trees) {
      if (!tree.wasMerged || !tree.lowerIsHashtableValue || !hasPinnedIterators(program, program[tree.lowerTree]))
         continue;
      assert(tree.lowerIter.valid() && program[tree.lowerIter].origin != nullptr && "pinnedBuilds: a hashtable's build iterator was not lowered");
      builds.insert(program[tree.lowerIter].origin);
   }
   return builds;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<const FIterator*> factDB::gen::sizeSlotBuilds(const IRResolution& res, HTVMode mode) {
   std::unordered_set<const FIterator*> builds;
   if (mode != HTVMode::LAZY || !SettingBase::getSetting<bool>("codegen.cacheCountStar")->get() ||
       !SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get())
      return builds;
   const IRProgram& program = res.program();
   for (const IRTree& tree : program.trees) {
      if (tree.isComposed)
         continue;
      const LayoutMap& layout = res.layout(tree.self);
      for (uint32_t n = 0; n != tree.nodes.size(); ++n) {
         const NodeRef index = chainIndexNode(program, layout, NodeRef{tree.self.idx, n});
         if (!index.valid())
            continue;
         const IterRef build = program[index].indexIter;
         assert(build.valid() && program[build].origin != nullptr && "sizeSlotBuilds: a chain's build iterator was not lowered");
         builds.insert(program[build].origin);
      }
   }
   return builds;
}
// ---------------------------------------------------------------------------------------------------
