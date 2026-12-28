#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
#include <optional>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits the `using ListType<N> = ...;` block for one tree, as ir::resolveLayout decided each node's storage.
void genListTypes(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, const ir::IRResolution& res, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
/// Whether the hashtable the build-side iterator `build` fills stores `std::tuple<size_t, Iterator>`, the size slot the
/// count caches read (FTreeUtil::hashtableValueHasSizeSlot, decided per query in CodegenFactorized::open).
bool sizeSlot(const ir::IRProgram& program, ir::IterRef build);
/// The build-side iterator a hash chain entry stores (`entry` is the entry's value; `build` the iterator that filled the
/// hashtable): `std::get<1>` of the `std::tuple<size_t, Iterator>` where the value has the size slot, else the value.
FWContainer chainEntryIterator(const ir::IRProgram& program, ir::IterRef build, FWContainer entry);
/// The flat tuples one ChainList entry stands for: its stored iterator's iteratedTupleSize(true). The iterator sits at
/// a fixed position of a finished tree, so the cached count is the same for every reader; the count's Prepare stage
/// clears the position counts iterableSize leaves (CodegenFactorized.cpp). Every whole-entry count goes through here.
FWContainer chainEntryTuples(const ir::IRProgram& program, ir::IterRef build, FWContainer entry);
/// Multiplies a ChainList's tuple count into `product`: every node below the Index node lives behind the
/// entries' stored iterators, so the count is the sum of their iteratedTupleSize(), not the chain's length.
/// `id` names the local variables; `build` filled the chain's hashtable.
void emitChainListTupleCount(const ir::IRProgram& program, ir::IterRef build, const FWContainer& list, const FWContainer& product, uint32_t id, FileWriter& out);
/// Whether the tuples of a whole list of the ChainList node `chain` are memoized in the chain's head entry
/// (cachedChainListTuples). Not where the hashtable has no size slot or keeps its entries' own counts in it
/// (IRResolution::chainEntriesKeepOwnCount). Only for iteratedTupleSize, which runs on finished trees.
bool chainSumCached(const ir::IRProgram& program, const ir::IRResolution& res, const ir::LayoutMap& layout, ir::NodeRef chain);
/// The flat tuples of the whole ChainList `list`, the sum of its entries' own counts, memoized in its head entry
/// (ChainList::cachedEntrySum); only where chainSumCached. `id` names the lambda's parameter; `build` filled the chain's
/// hashtable.
FWContainer cachedChainListTuples(const ir::IRProgram& program, ir::IterRef build, FWContainer list, uint32_t id);
/// The build-side iterator whose hashtable holds the chain of the ChainList node `chain`: its Index node's indexIter.
ir::IterRef chainBuild(const ir::IRProgram& program, const ir::LayoutMap& layout, ir::NodeRef chain);
/// For a ChainList holding a view's own chain (a real tree copied a view element, LAZY): the member path from `base`
/// to that view's iterator (`base`, `base.upper`, ...); the caller stores `emplace_back(<path>.ht, <path>.lowerBegin)`.
/// nullopt otherwise, or when a real tree in between holds the chain. Throws when the view is not reached by `upper`.
std::optional<std::string> viewChainOwnerPath(const ir::IRProgram& program, const ir::IRLayout& layout, ir::TreeRef fromTree, const std::string& base,
                                              const std::string& context);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
