#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
#include <optional>
#include <unordered_set>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
class FTree;
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits the struct for `tree` and, first, for the trees it was merged from (single-node / view / real). An unhandled
/// shape gets a `// not generated yet` comment or throws. `res` memoizes the resolvers for the whole recursion.
void genStruct(const ir::IRProgram& program, ir::TreeRef tree, FileWriter& out,
               std::unordered_set<uint32_t>& generatedTrees, HTVMode mode, const ir::IRResolution& res);
// ---------------------------------------------------------------------------------------------------
/// State shared across every tree of one query: one IRProgram and one `generated` set, so a tree merged into several
/// others is lowered and emitted once. `mode` is read once by the caller from codegen.factorized.useHTV.
struct EmitState {
   ir::IRProgram program;
   std::unordered_set<uint32_t> generated;
   HTVMode mode = HTVMode::NONE;
   /// The query's one resolution memo, created on first use (after `mode` is set); lowering only appends trees, so
   /// its entries stay valid as later roots are lowered.
   std::optional<ir::IRResolution> res;
};
// ---------------------------------------------------------------------------------------------------
/// Lowers `tree` into `state` and emits it, and the trees it was merged from, once each.
void genStruct(EmitState& state, const FTree& tree, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
/// The build-side iterators whose hashtable gets the size slot (FTreeUtil::setSizeSlotBuilds): under LAZY with count(*)
/// caching and the hashtable caches on, those whose chain some real tree's ChainList holds. Every reader checks the
/// same predicate. All trees of the query must be lowered into `res`'s program.
std::unordered_set<const FIterator*> sizeSlotBuilds(const ir::IRResolution& res, HTVMode mode);
/// The build iterators whose TopInsert hashtable stores `PinnedIterator<N>` (FTreeUtil::hashtableValueIsPinned): every
/// TopInsert-merged tree's lower iterator whose own tree emits a pinned instance (hasPinnedIterators).
std::unordered_set<const FIterator*> pinnedBuilds(const ir::IRProgram& program);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
