#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
#include <optional>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Emits `struct FactorizedIterator<N> { ... };` for every iterator of a view (composed) tree.
void genViewIteratorStruct(const ir::IRProgram& program, ir::TreeRef tree, const ir::LayoutMap& layout, HTVMode mode, const ir::IRResolution& res, FileWriter& out);
/// The chain's owner cursor -- the chain view's own `Iterate<N>` (GenViewCursor.cpp's emitChainRoot) -- reached from
/// `base` through `upper` `walked.hops` times and started at the chain's head: `base.upper....begin<N>().restart()`. Every walk of an
/// upstream chain starts its owner this way; the References in between only ride it.
FWContainer chainOwnerStart(const ir::IRProgram& program, const std::string& base, const ir::WalkedChain& walked);
/// Opens a chain walk of appendEmptyTreeHTV or insertAsChild (`walk`) in `walkTree`: rewinds the chain `nodeInHalf` steps,
/// read through `halfIter` as `base` (chainToRewind), checks it is `chainRoot`'s and has no other owner, and emits
/// `for (auto <loopVar> = <owner>.begin<N>().restart(); !<loopVar>.isLast(); ++<loopVar>) {`.
void emitChainWalkOpening(const ir::IRResolution& res, ir::IterRef halfIter, ir::NodeRef nodeInHalf, bool readsIterator, const char* walk, ir::TreeRef walkTree,
                          ir::NodeRef node, ir::NodeRef chainRoot, const std::string& base, const FWContainer& loopVar, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
