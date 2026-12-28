#include "factDB/newftree/gen/GenInsertAsChild.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/gen/GenView.hpp"
#include "factDB/newftree/ir/IRChainRecord.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <vector>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
bool hasNonReferenceChild(const IRProgram& program, NodeRef ref) {
   for (NodeRef child : program[ref].children)
      if (program[child].kind != IRNode::Kind::Reference)
         return true;
   return false;
}
// ---------------------------------------------------------------------------------------------------
FWContainer tupleType(const std::vector<const IU*>& ius) {
   return fw::fmt("std::tuple<{}>", fw::iter(ius | std::views::transform([](const IU* iu) { return fw::fmt("const {}*", iu->type); })));
}
// ---------------------------------------------------------------------------------------------------
void emitInsertHandleStorageBody(const IRProgram& program, TreeRef treeRef, NodeRef ref, std::vector<const IU*> currentIUs, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];
   for (NodeRef c : node.collectedNodes)
      currentIUs.push_back(program[c].pivot());

   out << fw::fmt("std::unordered_map<{}, {}::{}::Iterator, HashTuple> handle{}map;", tupleType(currentIUs), treeName(tree), listTypeName(node), node.legacyId) << fw::endl();

   for (NodeRef child : node.children) {
      // A reference is spliced into its parent via .merge() each time: no list and no handle of its own to cache.
      if (program[child].kind == IRNode::Kind::Reference)
         continue;
      emitInsertHandleStorageBody(program, treeRef, child, currentIUs, out);
   }
}
// ---------------------------------------------------------------------------------------------------
// The `.merge()` splice of every Reference child of `ref` into `handleVar`. IUs are read off `readBase` (`toInsert`, or
// a chain walk's cursor) and qualified by the lower tree's class name. A Reference holding a view's own chain (LAZY)
// stores that chain from the view instead (viewChainOwnerPath): there is no list to splice.
void emitReferenceMerges(const IRProgram& program, const LayoutMap& layout, const IRTree& lowerTree, NodeRef ref, const FWContainer& handleVar, const FWContainer& readBase, FileWriter& out) {
   for (NodeRef child : program[ref].children) {
      const IRNode& childNode = program[child];
      if (childNode.kind != IRNode::Kind::Reference)
         continue;
      if (const auto path = viewChainOwnerPath(program, layout.at(child), lowerTree.self, "toInsert",
                                               "insertAsChild, Reference " + std::to_string(childNode.legacyId))) {
         out << fw::fmt("std::get<{}>(*{}).emplace_back({}.ht, {}.lowerBegin);", childSlot(program, layout, ref, child), handleVar, *path, *path) << fw::endl();
         continue;
      }
      out << fw::fmt("std::get<{}>(*{}).merge({}.get<{}>());", childSlot(program, layout, ref, child), handleVar, readBase, pbEnumValue(lowerTree, *childNode.ius.front())) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
// Inserts `ref` and recurses into every non-Reference child; `parent` (an expression) and `parentUseCached` are the
// caller's parent element and cache flag. `ref`'s lower counterpart (translate) decides whether it wraps an unwalked
// chain, which is then inserted once per alternative.
void emitInsertAsChildBody(const IRProgram& program, const IRResolution& res, TreeRef treeRef, const LayoutMap& layout, NodeRef ref, std::vector<const IU*> currentIUs, bool caching, bool readsToInsert, const FWContainer& parent, const FWContainer& parentUseCached, const FWContainer& readBase, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRTree& lowerTree = program[tree.lowerTree];
   const IRNode& node = program[ref];

   const NodeRef lowerNode = program.translate(ref, tree.lowerTree);
   // The walk is begun on the lower tree's iterator, so the lower tree must be the chain-backed view: a chain chased
   // from a real lower tree's node can belong to an unrelated view.
   const bool lowerIsChainBacked = res.isChainBacked(program[tree.lowerTree]);
   const IRLayout* rec = lowerIsChainBacked && lowerNode.valid() ? &res.layout(tree.lowerTree).at(lowerNode) : nullptr;
   const NodeRef chainRoot = rec != nullptr ? rec->chainRoot : NodeRef{};
   // A live chain nobody walks (the chain record), and the lower tree's iterator does not step it either: otherwise
   // `toInsert` already sits at one alternative.
   const bool wrapsChainRoot = chainRoot.valid() && rec->chainLive && rec->chainWalker == IRLayout::ChainWalker::Nobody &&
      !readerStepsChain(res, tree.lowerIter, chainRoot);
   const FWContainer innerReadBase = wrapsChainRoot ? fw::fmt("chain{}", node.legacyId) : fw::fmt("{}", readBase);
   if (wrapsChainRoot) {
      // Every alternative for the current row, so the walk restarts at the chain's head as the chain's owner: an
      // earlier walk may have drained a shared upstream chain.
      emitChainWalkOpening(res, tree.lowerIter, lowerNode, readsToInsert, "insertAsChild", treeRef, ref, chainRoot, "toInsert", innerReadBase, out);
   }

   for (NodeRef c : node.collectedNodes)
      currentIUs.push_back(program[c].pivot());

   for (const IU* iu : node.ius)
      out << fw::fmt("auto& {} = {}.get<{}>();", iu, innerReadBase, pbEnumValue(lowerTree, *iu)) << fw::endl();

   const FWContainer handleVar = fw::fmt("handle{}", node.legacyId);
   const FWContainer pbEnum = pbEnumValue(tree, *node.ius.front());
   const auto ius = fw::iter(node.ius);

   if (!hasNonReferenceChild(program, ref)) {
      // Nothing below to cache: push straight through.
      out << fw::fmt("[[maybe_unused]] auto {} = container.push_back({}, {}, {});", handleVar, parent, pbEnum, ius) << fw::endl();
      emitReferenceMerges(program, layout, lowerTree, ref, handleVar, innerReadBase, out);
      if (wrapsChainRoot)
         out << "}" << fw::endl();
      return;
   }

   const FWContainer tupleVar = fw::fmt("tuple{}", node.legacyId);
   out << fw::fmt("[[maybe_unused]] auto {} = std::make_tuple({});", tupleVar, fw::iter(currentIUs | std::views::transform([](const IU* iu) { return fw::fmt("&{}", iu); }))) << fw::endl();

   if (caching) {
      out << fw::fmt("bool useCached{0} = {1} && hs.handle{0}map.contains({2});", node.legacyId, parentUseCached, tupleVar) << fw::endl()
          << fw::fmt("if (!useCached{}) {{", node.legacyId) << fw::endl()
          << fw::fmt("auto {} = container.push_back({}, {}, {});", handleVar, parent, pbEnum, ius) << fw::endl()
          << fw::fmt("hs.handle{0}map[{1}] = std::move({2});", node.legacyId, tupleVar, handleVar) << fw::endl();
      emitReferenceMerges(program, layout, lowerTree, ref, handleVar, innerReadBase, out);
      out << "}" << fw::endl()
          << fw::fmt("auto {} = hs.handle{}map[{}];", handleVar, node.legacyId, tupleVar) << fw::endl();
   } else {
      out << fw::fmt("auto {} = container.push_back({}, {}, {});", handleVar, parent, pbEnum, ius) << fw::endl();
      emitReferenceMerges(program, layout, lowerTree, ref, handleVar, innerReadBase, out);
   }

   const FWContainer myUseCached = caching ? fw::fmt("useCached{}", node.legacyId) : fw::nop();
   for (NodeRef child : node.children) {
      if (program[child].kind == IRNode::Kind::Reference)
         continue;
      emitInsertAsChildBody(program, res, treeRef, layout, child, currentIUs, caching, readsToInsert && !wrapsChainRoot, fw::fmt("*handle{}", node.legacyId), myUseCached, innerReadBase, out);
   }

   if (wrapsChainRoot)
      out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genInsertHandleStorage(const IRProgram& program, TreeRef treeRef, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   out << "struct InsertHandleStorage {" << fw::endl();
   emitInsertHandleStorageBody(program, treeRef, tree.insertedNode, {}, out);
   out << "};" << fw::endl()
       << "static InsertHandleStorage createHandleStorage() { return {};}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genInsertAsChild(const IRProgram& program, const IRResolution& res, TreeRef treeRef, const LayoutMap& layout, bool caching, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRTree& lowerTree = program[tree.lowerTree];
   const IRNode& lastMerged = program[tree.lastMergedNode];
   const IRNode& root = program[tree.root];

   const FWContainer hsParam = caching ? fw::fmt(", [[maybe_unused]] InsertHandleStorage& hs") : fw::nop();
   const FWContainer rootUseCached = fw::fmt("useCached{}", root.legacyId);

   // LAZY: the inserted node is a ChainList. The probe hands over the key's whole hash chain (`std::tie(hashtable,
   // entry)`, CodegenFactorized.cpp), adopted as one element; the lower tree's rows stay behind the entries.
   if (const IRNode& inserted = program[tree.insertedNode]; inserted.kind == IRNode::Kind::Index) {
      out << fw::fmt("void insertAsChild({}::ElementType& parent0, const std::tuple<const {}&, {}::Entry*>& toInsert{}) {{",
                     listTypeName(lastMerged), hashtableTypeName(inserted), hashtableTypeName(inserted), hsParam)
          << fw::endl()
          << fw::fmt("std::get<{}>(parent0).emplace_back(std::get<0>(toInsert), std::get<1>(toInsert));",
                     childSlot(program, layout, tree.lastMergedNode, tree.insertedNode))
          << fw::endl()
          << "}" << fw::endl();
      return;
   }

   // Non-const `toInsert`: a chain walk begins the chain's owner cursor through it, which moves the view's `lower`.
   // After a TopInsert it is the hashtable entry's stored (pinned) iterator, after a BottomInsert the probe side's own.
   // The parent is taken as the element, whatever holds it.
   const FWContainer toInsertType = lowerIteratorName(program, tree);
   out << fw::fmt("void insertAsChild({}::ElementType& parent0, {}::{} toInsert{}) {{",
                  listTypeName(lastMerged), treeName(lowerTree), toInsertType, hsParam)
       << fw::endl()
       << fw::fmt("[[maybe_unused]] bool {} = true;", rootUseCached) << fw::endl()
       << "auto& container = *this;" << fw::endl();

   emitInsertAsChildBody(program, res, treeRef, layout, tree.insertedNode, {}, caching, true, FWContainer("parent0"), rootUseCached, FWContainer("toInsert"), out);

   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
