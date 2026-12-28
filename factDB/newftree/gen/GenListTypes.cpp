#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/generator/fnode/ListTypes.hpp" // reused: FNodeListTypes::getListType
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <cassert>
#include <ranges>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
/// Container class for an owning list, by getListType() (tlsBase, threadPool, listType, inline, lock rules).
std::string listClass(bool isRoot, bool needsLock, bool owning) {
   auto [type, needLockReally] = FNodeListTypes::getListType(isRoot, needsLock);
   return infra::list::toClassName(type, owning) + (needLockReally && owning && !infra::list::hasBuiltInLock(type) ? "Lockable" : "");
}
// ---------------------------------------------------------------------------------------------------
/// The owning-or-referencing variant of the list class, for a list shared per join key (IRLayout::sharedPerKey). Only
/// FastDeque has one; its lock is built in.
std::string hybridListClass(bool isRoot, bool needsLock) {
   auto type = FNodeListTypes::getListType(isRoot, needsLock).first;
   if (type != infra::list::ListTypeEnum::FastDequeEnum && type != infra::list::ListTypeEnum::FastDequeEnumInlining)
      throw std::logic_error("shareBottomInsertLists: list type " + std::string(infra::list::toString(type)) + " has no HybridFastDeque variant");
   return "factDB::infra::list::Hybrid" + std::string(infra::list::toString(type));
}
// ---------------------------------------------------------------------------------------------------
void emitOwned(const IRProgram& program, const IRTree& tree, const IRNode& node, const IRLayout& layout, FileWriter& out) {
   // Reference and index nodes do not own their storage; the container is spelled non-owning for them.
   const bool owning = node.kind == IRNode::Kind::Owning || node.kind == IRNode::Kind::Merged;

   // The tuple members in resolved slot order, the order every accessor indexes by.
   std::vector<std::pair<uint32_t, std::string>> members;
   const auto& slots = layout.slots;
   if (slots.hasSize)
      members.emplace_back(0u, "size_t /*iterated subtree size*/");
   for (size_t i = 0; i != node.ius.size(); ++i)
      members.emplace_back(slots.ius[i], node.ius[i]->type.toString());
   for (size_t i = 0; i != node.children.size(); ++i)
      members.emplace_back(slots.children[i], "ListType" + std::to_string(program[node.children[i]].legacyId));
   std::sort(members.begin(), members.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

   auto tupleMembers = fw::iter(members | std::views::transform([](const auto& m) { return m.second; }));
   if (layout.sharedPerKey) {
      // Elements with equal join key share one list: the key's first element owns it, every later one references it
      // (HybridFastDeque, bound by the grouping pass after the build), so every reader of ListType<N> reads the key's list.
      if (!owning)
         throw std::logic_error("shareBottomInsertLists: shared node " + std::to_string(node.legacyId) + " is spelled non-owning");
      out << fw::fmt("using {} = /*{}*/ {}<std::tuple<{}>>;", listTypeName(node), node.pivot(), hybridListClass(node.self == tree.root, node.needsLock), tupleMembers)
          << fw::endl();
      return;
   }
   out << fw::fmt("using {} = /*{}*/ {}<std::tuple<{}>>;", listTypeName(node), node.pivot(),
                  listClass(node.self == tree.root, node.needsLock, owning), tupleMembers)
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void emitViewRef(const IRProgram& program, const IRResolution& res, const IRTree& tree, const IRNode& node, const IRLayout& layout, FileWriter& out) {
   const IRTree& target = program[layout.typedAgainst];
   // A view node over a cursor member of the view's lower iterator: the view hands out that member of the hashtable
   // entry's stored iterator (getiter<N>Ref()), a PinnedCursor where the lower tree has a pinned instance. The append
   // cache that keeps and compares it (HandleStorage) is typed by this alias.
   const bool overStoredValue = tree.isComposed && tree.lowerIsHashtableValue && layout.typedAgainst == tree.lowerTree && hasPinnedIterators(program, target);
   // `r` may be the view's own copy of the node (HTV/LAZY) rather than the lower tree's: compare the lower tree's node.
   const auto isStoredMember = [&](NodeRef r) {
      if (!overStoredValue)
         return false;
      const NodeRef inLower = r.owner() == tree.lowerTree ? r : program.translate(r, tree.lowerTree);
      return inLower.valid() && (inLower == target.root || hasOwnPosition(program, tree.lowerIter, res.layout(tree.lowerTree), inLower));
   };
   // LAZY: a node the lower iterator has no position for, because the entry of a chain below the stored value pins it,
   // is handed out as the member of the iterator that entry stores: a PinnedCursor over that tree's list (followed
   // through further pinning entries).
   const auto pinnedInEntry = [&](NodeRef r) -> std::optional<FWContainer> {
      if (!overStoredValue)
         return std::nullopt;
      NodeRef inTree = r.owner() == tree.lowerTree ? r : program.translate(r, tree.lowerTree);
      IterRef iter = tree.lowerIter;
      if (!inTree.valid() || inTree == target.root || hasOwnPosition(program, iter, res.layout(tree.lowerTree), inTree))
         return std::nullopt;
      while (inTree.valid()) {
         const ChainPosition pos = chainPosition(program, iter, res.layout(inTree.owner()), inTree);
         if (!pos.valid() || !pos.inBuild.valid() || !hasPinnedIterators(program, program[pos.build.owner()]))
            return std::nullopt;
         inTree = pos.inBuild;
         iter = pos.build;
         if (hasOwnPosition(program, iter, res.layout(inTree.owner()), inTree))
            return fw::fmt("PinnedCursor<{}::{}>", treeName(program[inTree.owner()]), listTypeName(program[inTree]));
      }
      return std::nullopt;
   };
   auto named = fw::iter(layout.refs | std::views::transform([&](NodeRef r) {
                            if (isStoredMember(r))
                               return fw::fmt("PinnedCursor<{}::{}>", treeName(target), listTypeName(program[r]));
                            if (std::optional<FWContainer> pinned = pinnedInEntry(r))
                               return std::move(*pinned);
                            return fw::fmt("{}::{}::Iterator", treeName(target), listTypeName(program[r]));
                         }));
   // The pivot IU is named in a comment, as for owning lists: it tells what a ListType belongs to.
   if (layout.kind == IRLayout::Kind::ViewAlias) {
      out << fw::fmt("using {} = /*{}*/ {}::{};", listTypeName(node), node.pivot(), treeName(target),
                     listTypeName(program[layout.refs.front()]))
          << fw::endl();
   } else if (layout.refs.size() == 1) {
      out << fw::fmt("using {} = /*{}*/ IteratorWrapper<{}>;", listTypeName(node), node.pivot(), named) << fw::endl();
   } else {
      out << fw::fmt("using {} = /*{}*/ IteratorWrapper<std::tuple<{}>>;", listTypeName(node), node.pivot(), named) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
// A ChainList: the node's storage is the hash chain, typed by its Index node's indexIter (asserted lowered).
// `indexNode` is `node`, or for a Reference the Index node it ends at, whose chain it adopts.
void emitChainList(const IRProgram& program, const IRNode& node, const IRNode& indexNode, FileWriter& out) {
   assert(indexNode.indexIter.valid() && "Index node's own index iterator was never lowered into this program");
   const IRIterator& indexIterator = program[indexNode.indexIter];
   const FWContainer qualifiedIteratorName = fw::fmt("{}::{}", treeName(program[indexNode.indexIter.owner()]), storedIteratorName(program, indexNode.indexIter));
   const FWContainer valueType = gen::sizeSlot(program, indexNode.indexIter) ? fw::fmt("std::tuple<size_t, {}>", qualifiedIteratorName) : fw::fmt("{}", qualifiedIteratorName);
   algebra::HashTableTranslator htTranslator("hashtable", algebra::HashTableTranslator::genTypeTuple(hashKeyIUsOrThrow(indexIterator, "GenListTypes")), valueType);
   // per node: a tree can hold several index-backed nodes, each with its own hashtable
   out << fw::fmt("using {} = {};", hashtableTypeName(node), htTranslator.classname()) << fw::endl()
       << fw::fmt("using {} = /*{}*/ ChainList<{}>;", listTypeName(node), node.pivot(), hashtableTypeName(node)) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void emit(const IRProgram& program, const IRResolution& res, const IRTree& tree, NodeRef ref, const LayoutMap& layout, FileWriter& out) {
   const IRNode& node = program[ref];
   const IRLayout& nodeLayout = layout.at(ref);

   const auto emitChildren = [&] {
      for (NodeRef child : node.children)
         emit(program, res, tree, child, layout, out);
   };

   // Per layout kind, a node's alias comes after its children's where it names them, before them where it only
   // names another tree's.
   switch (nodeLayout.kind) {
      case IRLayout::Kind::OwnedList:
         emitChildren(); // this alias names its children's ListTypes, so they must exist first
         emitOwned(program, tree, node, nodeLayout, out);
         break;
      case IRLayout::Kind::ViewCursor:
      case IRLayout::Kind::ViewAlias:
         emitViewRef(program, res, tree, node, nodeLayout, out); // only ever names another tree's ListTypes
         emitChildren();
         break;
      case IRLayout::Kind::ChainList:
         emitChildren();
         emitChainList(program, node, nodeLayout.refs.empty() ? node : program[nodeLayout.refs.front()], out);
         break;
      case IRLayout::Kind::NotEmitted:
         emitChildren();
         break;
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
bool factDB::gen::sizeSlot(const IRProgram& program, IterRef build) {
   assert(build.valid() && program[build].origin != nullptr && "sizeSlot: a hashtable's build iterator, lowered from an FIterator");
   return FTreeUtil::hashtableValueHasSizeSlot(*program[build].origin);
}
// ---------------------------------------------------------------------------------------------------
IterRef factDB::gen::chainBuild(const IRProgram& program, const LayoutMap& layout, NodeRef chain) {
   const NodeRef index = chainIndexNode(program, layout, chain);
   assert(index.valid() && "chainBuild: not a ChainList");
   return program[index].indexIter;
}
// ---------------------------------------------------------------------------------------------------
FWContainer factDB::gen::chainEntryIterator(const IRProgram& program, IterRef build, FWContainer entry) {
   // `entry` by value and moved in: fw::fmt keeps a reference to an lvalue argument, which would dangle here.
   // Parenthesized without the slot, since callers apply postfix operators to it and `entry` may start with `*`.
   return sizeSlot(program, build) ? fw::fmt("std::get<1>({})", std::move(entry)) : fw::fmt("({})", std::move(entry));
}
// ---------------------------------------------------------------------------------------------------
FWContainer factDB::gen::chainEntryTuples(const IRProgram& program, IterRef build, FWContainer entry) {
   return fw::fmt("{}.iteratedTupleSize(true)", chainEntryIterator(program, build, std::move(entry)));
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::emitChainListTupleCount(const IRProgram& program, IterRef build, const FWContainer& list, const FWContainer& product, uint32_t id, FileWriter& out) {
   const FWContainer sum = fw::fmt("chainSum{}", id);
   out << fw::fmt("size_t {} = 0;", sum) << fw::endl()
       << fw::fmt("for (const auto& chainEntry{} : {})", id, list) << fw::endl()
       << fw::fmt("   {} += {};", sum, chainEntryTuples(program, build, fw::fmt("chainEntry{}", id))) << fw::endl()
       << fw::fmt("{} *= {};", product, sum) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
bool factDB::gen::chainSumCached(const IRProgram& program, const IRResolution& res, const LayoutMap& layout, NodeRef chain) {
   // The slot exists only where count(*) caching is on (CodegenFactorized::open).
   const IterRef build = chainBuild(program, layout, chain);
   return sizeSlot(program, build) && !res.chainEntriesKeepOwnCount(build);
}
// ---------------------------------------------------------------------------------------------------
FWContainer factDB::gen::cachedChainListTuples(const IRProgram& program, IterRef build, FWContainer list, uint32_t id) {
   const std::string entry = "chainEntry" + std::to_string(id);
   // Copies of `entry`, not the local: fw::fmt keeps a reference to an lvalue argument, which would dangle here.
   return fw::fmt("{}.cachedEntrySum([](const auto& {}) {{ return {}; }})", std::move(list), std::string(entry), chainEntryTuples(program, build, fw::fmt("{}", std::string(entry))));
}
// ---------------------------------------------------------------------------------------------------
std::optional<std::string> factDB::gen::viewChainOwnerPath(const IRProgram& program, const IRLayout& layout, TreeRef fromTree, const std::string& base,
                                                           const std::string& context) {
   if (layout.kind != IRLayout::Kind::ChainList || layout.refs.empty() || !program[layout.refs.front().owner()].isComposed)
      return std::nullopt;
   const TreeRef chainView = layout.refs.front().owner();
   std::string path = base;
   for (TreeRef cur = fromTree; cur != chainView;) {
      const IRTree& curTree = program[cur];
      // A real tree on the way holds the chain as its own ChainList, which the caller's `.merge()` adopts.
      if (!curTree.isComposed)
         return std::nullopt;
      if (!curTree.wasMerged)
         throw std::logic_error(context + ": the chain of FactorizedTable" + std::to_string(program[chainView].legacyRootId) +
                                " is not reached through `upper` from FactorizedTable" + std::to_string(program[fromTree].legacyRootId));
      cur = curTree.topTree;
      path += ".upper";
   }
   return path;
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genListTypes(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, const IRResolution& res, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   emit(program, res, tree, tree.root, layout, out);
}
// ---------------------------------------------------------------------------------------------------
