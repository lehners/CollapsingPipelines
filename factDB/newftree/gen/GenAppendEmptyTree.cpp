#include "factDB/newftree/gen/GenAppendEmptyTree.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenIterator.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/gen/GenView.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRViewQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <cassert>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// Whether the append cache has positions to compare in `topTree`. A table scan has none: its getiter<N>Ref() returns
// the row's values, so two equal rows would compare as one position and the second would be dropped. A scan visits each
// row once, so there is nothing to cache.
bool hasCachePositions(const IRTree& topTree) { return topTree.tableScan == nullptr; }
// ---------------------------------------------------------------------------------------------------
// The cache key of `ref` where neither NoneCache nor htvCacheKeys applies (HTV/LAZY over a real top tree): its
// collected nodes the top iterator requires, each with an `hs.iter<N>` slot (genAppendHandleStorage; a NotEmitted node
// has none). Naming a slot that is not declared does not compile.
std::vector<NodeRef> cachedCollectedNodes(const IRProgram& program, IterRef topIter, const LayoutMap& topLayout, NodeRef ref) {
   std::vector<NodeRef> result;
   if (!hasCachePositions(program[topIter.owner()]))
      return result;
   for (NodeRef c : program[ref].collectedNodes) {
      if (!isNodeRequired(program, topIter, c))
         continue;
      // LAZY: a node an entry pins has no position, so no `hs.iter<N>`: no caching for this node.
      if (!hasOwnPosition(program, topIter, topLayout, c))
         return {};
      if (!isViewChainRoot(program, c)) {
         const auto it = topLayout.find(c);
         if (it != topLayout.end() && it->second.kind == IRLayout::Kind::NotEmitted)
            // No `hs.iter<N>` to compare: give up caching for the node. Dropping its term would make the conjunction
            // `useCached` wrongly true.
            return {};
      }
      result.push_back(c);
   }
   return result;
}
// ---------------------------------------------------------------------------------------------------
void emitAppendHandleStorageBody(const IRProgram& program, TreeRef treeRef, NodeRef ref, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];
   // Owned by the lower half: insertAsChild fills it, nothing to cache.
   if (program.translate(ref, tree.lowerTree).valid())
      return;
   // A Reference node is spliced with `.merge()` each time, and its children are the referenced tree's: no handles.
   if (node.kind == IRNode::Kind::Reference)
      return;
   out << fw::fmt("{}::{}::Iterator handle{};", treeName(tree), listTypeName(node), node.legacyId) << fw::endl();
   for (NodeRef child : node.children)
      emitAppendHandleStorageBody(program, treeRef, child, out);
}
// ---------------------------------------------------------------------------------------------------
// The chain root whose alternatives `ref` is materialized once per (emitAppendEmptyTreeNode's `wrapsChainRoot`
// loop), invalid when `ref` is materialized once: the chain record of `ref`'s counterpart in the top view names a live
// chain nobody walks (case 2). See emitAppendEmptyTreeNode for the root and merge-chain exclusions.
NodeRef chainWalkedBy(const IRProgram& program, const IRTree& tree, const LayoutMap& topLayout, NodeRef ref, bool isRoot, bool isMergingNode) {
   // A real top tree's iterator steps everything it requires itself, a ChainList's chain included: append runs once
   // per position. HTV chains exist only in views.
   if (!program[tree.topTree].isComposed || isRoot || isMergingNode)
      return {};
   const NodeRef topChild = program.translate(ref, tree.topTree);
   if (!topChild.valid())
      return {};
   const IRLayout& rec = topLayout.at(topChild);
   return rec.chainRoot.valid() && rec.chainLive && rec.chainWalker == IRLayout::ChainWalker::Nobody ? rec.chainRoot : NodeRef{};
}
// ---------------------------------------------------------------------------------------------------
// The HTV cache key of one level of the merge chain: every top-iterator position a value pushed in the level's `if
// (!useCached)` block is read from, as far as the iterator exposes it (getiter<N>Ref()). Left out: the merged child,
// nodes the lower tree fills, Reference children and chain-walked subtrees.
void collectHTVCacheKey(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& topLayout, HTVMode mode, NodeRef ref, bool isLevel, std::vector<NodeRef>& key) {
   const IRNode& node = program[ref];
   for (NodeRef c : node.collectedNodes)
      if (std::find(key.begin(), key.end(), c) == key.end() && declaresGetIterRef(res, tree.topTree, tree.topIter, c))
         key.push_back(c);
   for (NodeRef child : node.children) {
      if (isLevel && child == node.mergedChild)
         continue;
      if (program.translate(child, tree.lowerTree).valid() || program[child].kind == IRNode::Kind::Reference)
         continue;
      if (chainWalkedBy(program, tree, topLayout, child, false, false).valid())
         continue;
      collectHTVCacheKey(program, res, tree, topLayout, mode, child, false, key);
   }
}
// ---------------------------------------------------------------------------------------------------
using HTVCacheKeys = std::unordered_map<NodeRef, std::vector<NodeRef>>;
// The key of every cached level of `tree`'s appendEmptyTreeHTV: the root and each `mergedChild` after it (the
// merge chain, never itself chain-walked -- see emitAppendEmptyTreeNode's `isMergingNode`).
HTVCacheKeys htvCacheKeys(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& topLayout, HTVMode mode) {
   HTVCacheKeys keys;
   for (NodeRef level = tree.root; level.valid(); level = program[level].mergedChild)
      collectHTVCacheKey(program, res, tree, topLayout, mode, level, true, keys[level]);
   return keys;
}
// ---------------------------------------------------------------------------------------------------
void emitPushBack(const IRProgram& program, const IRTree& tree, NodeRef ref, bool isRoot, const FWContainer& lastHandle, FileWriter& out) {
   const IRNode& node = program[ref];
   const bool tlsBase = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   const FWContainer pbEnum = pbEnumValue(tree, *node.ius.front());
   const auto ius = fw::iter(node.ius);
   if (isRoot)
      out << fw::fmt("hs.handle{} = container.push_back({}, {}{});", node.legacyId, pbEnum, ius, (tlsBase ? fw::fmt(", local") : fw::nop())) << fw::endl();
   else
      out << fw::fmt("hs.handle{} = container.push_back(*{}, {}, {});", node.legacyId, lastHandle, pbEnum, ius) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Reserves room in `currentNodeRef`'s element for the rows of `mergedChildRef`: the product of the lengths of the lists
// its collected nodes have at the current position in the before-merge trees.
void emitReserveAllocationSize(const IRProgram& program, const IRTree& tree, const LayoutMap& topLayout, const LayoutMap& lowerLayout, IterRef topIter, NodeRef currentNodeRef, NodeRef mergedChildRef, FileWriter& out) {
   // A view top tree has no slots (childSlot) to read the list lengths from: no reserve.
   if (program[tree.topTree].isComposed)
      return;
   out << "size2reserve = 1;" << fw::endl();
   for (NodeRef curChild : program[mergedChildRef].collectedNodes) {
      const NodeRef parent = program[curChild].parent;
      assert(parent.valid()); // a collected node reached here is never a before-merge tree's own root
      const LayoutMap& parentLayout = (TreeRef{parent.tree} == tree.topTree) ? topLayout : lowerLayout;
      // LAZY: at or below a ChainList the top tree has no slots; the node's list is the one the top iterator itself
      // begins from (the build side's list in the current chain entry), or none when the entry pins the node.
      if (&parentLayout == &topLayout && topIter.valid() && (parentLayout.at(parent).kind == IRLayout::Kind::ChainList || chainPosition(program, topIter, topLayout, curChild).valid())) {
         if (const FWContainer list = childListExpr(program, topIter, topLayout, parent, curChild, "iterator."); !list.isNOP())
            out << fw::fmt("size2reserve *= {}.size();", list) << fw::endl();
         continue;
      }
      out << fw::fmt("size2reserve *= std::get<{}>(*iterator.{}).size();", childSlot(program, parentLayout, parent, curChild), iteratorVar(program[parent])) << fw::endl();
   }
   out << fw::fmt("container.reserve(hs.handle{}, {}, size2reserve);", program[currentNodeRef].legacyId, pbEnumValue(tree, *program[mergedChildRef].ius.front())) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Fills `child`, a Reference child of `ref`, from the top tree when `ref` is appended; false if `child` is no Reference.
// `topChainRoot`/`wrapsChainRoot`: the chain walk `ref` is appended in (emitAppendEmptyTreeNode), if any.
bool emitReferenceChild(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& layout, const LayoutMap& topLayout, NodeRef ref, NodeRef child, NodeRef topChainRoot, bool wrapsChainRoot,
                        const FWContainer& innerReadBase, const FWContainer& thisHandle, FileWriter& out) {
   const IRNode& childNode = program[child];
   // LAZY: a Reference holding a view's own chain stores that chain (viewChainOwnerPath): there is no list to splice.
   if (const auto path = childNode.kind == IRNode::Kind::Reference ?
          viewChainOwnerPath(program, layout.at(child), tree.topTree, "iterator", "appendEmptyTree of FactorizedTable" + std::to_string(tree.legacyRootId)) :
          std::nullopt) {
      out << fw::fmt("std::get<{}>(*{}).emplace_back({}.ht, {}.lowerBegin);", childSlot(program, layout, ref, child), thisHandle, *path, *path) << fw::endl();
      return true;
   }
   if (childNode.kind == IRNode::Kind::Reference) {
      // A Reference child is merged from the top tree's get<>(), which is its whole list if the top tree stores it;
      // without storage the node is a chain root and get<>() its current entry's scalar, which `.merge()` cannot take.
      // Inside a chain walk the reads go through the chain cursor instead.
      const NodeRef childInTop = program.translate(child, tree.topTree);
      const bool childHasStorageInTop = !wrapsChainRoot && childInTop.valid() && topLayout.contains(childInTop) &&
         topLayout.at(childInTop).kind != IRLayout::Kind::NotEmitted;
      // Inside a chain walk: a whole list iff the entry's iterator's tree stores the child and does not fix it.
      const auto childListInChainEntry = [&] {
         const IterRef entryIter = program[topChainRoot].indexIter;
         if (!entryIter.valid())
            return false;
         const NodeRef inEntry = program.translate(child, entryIter.owner());
         const LayoutMap& entryLayout = res.layout(entryIter.owner());
         return inEntry.valid() && !isNodeRequired(program, entryIter, inEntry) && entryLayout.contains(inEntry) &&
            entryLayout.at(inEntry).kind != IRLayout::Kind::NotEmitted;
      };
      const bool childHasStorage = wrapsChainRoot ? childListInChainEntry() : childHasStorageInTop;
      // Only without storage: a stored child is merged whole, even when its storage is a LAZY ChainList.
      // Any chain behind it its own tree does not walk, live or not: the guard below must stay loud.
      const NodeRef childTopChild = program.translate(child, tree.topTree);
      const IRLayout* childRec = !childHasStorage && childTopChild.valid() && program[tree.topTree].isComposed ? &topLayout.at(childTopChild) : nullptr;
      const NodeRef childChainRoot = childRec != nullptr && childRec->chainWalker != IRLayout::ChainWalker::OwnTree ? childRec->chainRoot : NodeRef{};
      const bool childWrapsChainRootDirectly = childChainRoot.valid();
      // Not supported yet: it needs walking the chain and pushing each entry, not a single .merge(). Emitting a
      // comment instead would leave the child's slot unfilled and compile, so generation fails here.
      if (childWrapsChainRootDirectly)
         throw std::logic_error("appendEmptyTree of FactorizedTable" + std::to_string(tree.legacyRootId) + ": Reference " + std::to_string(childNode.legacyId) +
                                " wraps the case-2 HTV chain root " + std::to_string(program[childChainRoot].legacyId) + " of FactorizedTable" +
                                std::to_string(program[childChainRoot.owner()].legacyRootId) + " directly, which append does not walk");
      out << fw::fmt("std::get<{}>(*{}).merge({}.template get<{}>());", childSlot(program, layout, ref, child), thisHandle, innerReadBase, pbEnumValue(program[tree.topTree], *childNode.ius.front())) << fw::endl();
      return true;
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
// Appends `ref`'s row and its subtree. `isMergingNode` marks the merge chain (root and each mergedChild); its last node
// is where the lower tree is inserted and returns the handle. `lastHandle` is the parent's handle, `readBase` what
// `.get<>()` reads through: `iterator`, or inside a chain walk the walk's cursor.
void emitAppendEmptyTreeNode(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, const LayoutMap& topLayout, const LayoutMap& lowerLayout, IterRef topIter, NodeRef ref, bool isRoot, bool isMergingNode, bool caching, const HTVCacheKeys* htvKeys, const IRResolution& res, bool readsTopIterator, const FWContainer& lastHandle, const FWContainer& readBase, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];

   // The chain this node is appended once per alternative of (chainWalkedBy): only a case-2 chain, live from the top
   // tree, and never at the root or on the merge chain, which are single join-determined positions. The node can be the
   // chain root itself.
   const NodeRef topChainRoot = chainWalkedBy(program, tree, topLayout, ref, isRoot, isMergingNode);
   const bool wrapsChainRoot = topChainRoot.valid();

   const FWContainer innerReadBase = wrapsChainRoot ? fw::fmt("chain{}", node.legacyId) : fw::fmt("{}", readBase);
   if (wrapsChainRoot) {
      // Every alternative for the current row: the walk restarts at the chain's head as its owner, since an earlier
      // walk may have drained it.
      emitChainWalkOpening(res, tree.topIter, program.translate(ref, tree.topTree), readsTopIterator, "appendEmptyTreeHTV", treeRef, ref, topChainRoot, "iterator",
                           innerReadBase, out);
   }

   // No caching inside a chain walk (every alternative is new). Under HTV the key is htvCacheKeys'.
   const std::vector<NodeRef> cached = !caching || wrapsChainRoot ? std::vector<NodeRef>{} : htvKeys != nullptr ? (htvKeys->contains(ref) ? htvKeys->at(ref) : std::vector<NodeRef>{}) :
                                                                                                                  cachedCollectedNodes(program, topIter, topLayout, ref);
   const bool emitCaching = !cached.empty();

   if (emitCaching) {
      for (NodeRef c : cached) {
         declcheck::use(declcheck::Member::HandleSlot, tree.legacyRootId, 0, program[c].legacyId, "GenAppendEmptyTree.cpp's cache check");
         declcheck::use(declcheck::Member::GetIterRef, program[tree.topTree].legacyRootId, program[tree.topIter].legacyId, program[c].legacyId,
                        "GenAppendEmptyTree.cpp's cache check");
      }
      out << "useCached &= " << fw::pushSeparator(" && ");
      for (NodeRef c : cached)
         out << fw::separator() << fw::fmt("hs.iter{0} == iterator.getiter{0}Ref()", program[c].legacyId);
      out << fw::popSeparator() << ";" << fw::endl()
          << "if (!useCached) {" << fw::endl();
      for (NodeRef c : cached)
         out << fw::fmt("hs.iter{0} = iterator.getiter{0}Ref();", program[c].legacyId) << fw::endl();
   }

   for (const IU* iu : node.ius)
      out << fw::fmt("auto& {} = {}.template get<{}>();", iu, innerReadBase, pbEnumValue(program[tree.topTree], *iu)) << fw::endl();

   emitPushBack(program, tree, ref, isRoot, lastHandle, out);

   const FWContainer thisHandle = fw::fmt("hs.handle{}", node.legacyId);
   for (NodeRef child : node.children) {
      if (child == node.mergedChild)
         continue; // handled below, after this node's own body
      if (program.translate(child, tree.lowerTree).valid())
         continue; // filled by insertAsChild instead -- see the note in emitAppendHandleStorageBody
      if (emitReferenceChild(program, res, tree, layout, topLayout, ref, child, topChainRoot, wrapsChainRoot, innerReadBase, thisHandle, out))
         continue;
      // Under HTV a non-merged child is part of this level's block and key (collectHTVCacheKey), not a
      // cached level of its own.
      emitAppendEmptyTreeNode(program, treeRef, layout, topLayout, lowerLayout, topIter, child, false, false, caching && htvKeys == nullptr, htvKeys, res, readsTopIterator && !wrapsChainRoot, thisHandle, innerReadBase, out);
   }

   if (node.mergedChild.valid())
      emitReserveAllocationSize(program, tree, topLayout, lowerLayout, topIter, ref, node.mergedChild, out);

   if (emitCaching)
      out << "}" << fw::endl();

   if (node.mergedChild.valid())
      emitAppendEmptyTreeNode(program, treeRef, layout, topLayout, lowerLayout, topIter, node.mergedChild, false, isMergingNode, caching, htvKeys, res, readsTopIterator && !wrapsChainRoot, thisHandle, innerReadBase, out);
   else if (isMergingNode)
      out << (caching ? fw::fmt("return {};", thisHandle) : fw::fmt("return std::make_tuple({}, hs);", thisHandle)) << fw::endl();

   if (wrapsChainRoot)
      out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// The loop that pins `ref`'s position in the probe pipeline, counted from the outermost (0): a view's lower half is
// the hash-chain entry the innermost loop probes, its upper half is pinned by the loops outside it.
int loopRank(const IRProgram& program, TreeRef view, NodeRef ref) {
   int depth = 0;
   for (TreeRef v = view; program[v].isComposed; v = program[v].topTree)
      ++depth;
   for (TreeRef v = view; program[v].isComposed; v = program[v].topTree, --depth) {
      if (program.translate(ref, program[v].lowerTree).valid())
         return depth;
      ref = program.translate(ref, program[v].topTree);
      assert(ref.valid());
   }
   return 0;
}
// ---------------------------------------------------------------------------------------------------
// The per-node append cache; calls arrive in lexicographic order of the loop ranks (0 outermost). A node is appended
// when its parent was or one of its positions (`key`) moved, unless a rank outside its deepest one that it does not
// depend on (`gates`) is past its first pass since an outer rank last moved: its rows were all appended during that
// pass. `cached` false: a position cannot be compared or the shape is outside this model; every call would append every
// node.
struct NoneCache {
   bool cached = true;
   std::vector<NodeRef> positions; // every compared position, an `hs.iter<N>` each
   std::unordered_map<NodeRef, int> rank;
   std::unordered_map<NodeRef, std::vector<NodeRef>> key;
   std::unordered_map<NodeRef, std::vector<int>> gates;
   std::vector<int> gatedRanks;
};
// ---------------------------------------------------------------------------------------------------
// `optionalSlots`: the HandleStorage holds a std::optional slot for every position with getiter<N>Ref() (HTV/LAZY with
// a view top tree, genAppendHandleStorage), so a node without a list type in the top layout can still be compared.
NoneCache noneCache(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& topLayout, bool optionalSlots = false) {
   NoneCache cache;
   const IRTree& topTree = program[tree.topTree];
   if (!hasCachePositions(topTree)) {
      cache.cached = false; // every node is appended in every call
      return cache;
   }
   const auto notEmitted = [&](NodeRef c) {
      const auto it = topLayout.find(c);
      const bool noListType = it != topLayout.end() && it->second.kind == IRLayout::Kind::NotEmitted;
      return noListType && !(optionalSlots && declaresGetIterRef(res, tree.topTree, tree.topIter, c));
   };
   // A required position the view iterator steps itself moves inside every chain loop: the pipeline walks the view
   // innermost. Stepped cursors nest by their cursor parents; two compared ones on one level would need the odometer's
   // order (checked below).
   std::unordered_map<NodeRef, int> steppedRank;
   if (topTree.isComposed) {
      int chainLoops = 0;
      for (TreeRef v = tree.topTree; program[v].isComposed; v = program[v].topTree)
         ++chainLoops;
      std::unordered_map<NodeRef, NodeRef> cursorParent;
      for (const IRCursor& cursor : res.viewCursors(tree.topIter).cursors) {
         cursorParent[cursor.node] = cursor.parent;
         if ((cursor.stepping != Stepping::Own && cursor.stepping != Stepping::Forwarded) || !isNodeRequired(program, tree.topIter, cursor.node))
            continue;
         int rank = chainLoops + 1;
         for (NodeRef p = cursor.parent; p.valid(); p = cursorParent.contains(p) ? cursorParent.at(p) : NodeRef{})
            if (steppedRank.contains(p))
               ++rank;
         steppedRank[cursor.node] = rank;
      }
   }
   std::unordered_map<NodeRef, std::set<int>> cumulative; // ranks of a node's and its ancestors' positions
   const auto visit = [&](auto& self, NodeRef ref, NodeRef parent) -> void {
      std::set<int> ranks = parent.valid() ? cumulative.at(parent) : std::set<int>{};
      std::vector<NodeRef>& key = cache.key[ref];
      for (NodeRef c : program[ref].collectedNodes) {
         if (isNodeRequired(program, tree.topIter, c)) {
            if (!hasOwnPosition(program, tree.topIter, topLayout, c) || (!isViewChainRoot(program, c) && notEmitted(c)))
               cache.cached = false;
         } else if (!topTree.isComposed) {
            continue; // a real top tree's iterator does not move it
         } else if (notEmitted(c) || !declaresGetIterRef(res, tree.topTree, tree.topIter, c)) {
            cache.cached = false; // pinned by the pipeline, but not exposed to compare
         }
         key.push_back(c);
         if (!cache.rank.contains(c)) {
            cache.rank[c] = steppedRank.contains(c) ? steppedRank.at(c) : topTree.isComposed ? loopRank(program, tree.topTree, c) :
                                                                                               0;
            cache.positions.push_back(c);
         }
         ranks.insert(cache.rank.at(c));
      }
      if (ranks.empty())
         cache.cached = false; // nothing tells two calls apart
      else
         for (int g = 0; g < *ranks.rbegin(); ++g)
            if (!ranks.contains(g))
               cache.gates[ref].push_back(g);
      // A node depending on a rank its parent skips would be appended past the parent's first pass, below a stale handle.
      if (parent.valid() && cache.gates.contains(parent))
         for (int g : cache.gates.at(parent))
            if (ranks.contains(g))
               cache.cached = false;
      cumulative[ref] = std::move(ranks);
      // A subtree behind a chain nobody walks (HTV/LAZY views; none under NONE) depends only on `ref`'s position: it is
      // appended with `ref`, once per alternative of the chain, and has no positions of its own here.
      for (NodeRef child : program[ref].children)
         if (!program.translate(child, tree.lowerTree).valid() && program[child].kind != IRNode::Kind::Reference &&
             (child == program[ref].mergedChild || !chainWalkedBy(program, tree, topLayout, child, false, false).valid()))
            self(self, child, ref);
   };
   visit(visit, tree.root, NodeRef{});
   std::set<int> gated, witnessed;
   for (const auto& [ref, gates] : cache.gates)
      gated.insert(gates.begin(), gates.end());
   for (NodeRef c : cache.positions)
      witnessed.insert(cache.rank.at(c));
   for (int g : gated)
      if (!witnessed.contains(g))
         cache.cached = false; // no position shows the rank moving
   std::set<int> steppedCompared;
   for (NodeRef c : cache.positions)
      if (steppedRank.contains(c) && !steppedCompared.insert(steppedRank.at(c)).second)
         cache.cached = false; // two stepped positions on one level
   std::stable_sort(cache.positions.begin(), cache.positions.end(), [&](NodeRef a, NodeRef b) { return cache.rank.at(a) < cache.rank.at(b); });
   cache.gatedRanks.assign(gated.begin(), gated.end());
   return cache;
}
// ---------------------------------------------------------------------------------------------------
// Whether `child`, a non-merged child of `ref` the top tree supplies, is a subtree behind a chain nobody walks.
bool isChainWalkedChild(const IRProgram& program, const IRTree& tree, const LayoutMap& topLayout, NodeRef ref, NodeRef child) {
   return child != program[ref].mergedChild && !program.translate(child, tree.lowerTree).valid() && program[child].kind != IRNode::Kind::Reference &&
      chainWalkedBy(program, tree, topLayout, child, false, false).valid();
}
// ---------------------------------------------------------------------------------------------------
// One node of the per-node cached append (NoneCache): `fresh<N>` says whether it is appended in this call. Its row is read
// and pushed inside `if (fresh<N>)`; its non-merged children and its merged child follow, each with its own test.
void emitAppendNodeNone(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& layout, const LayoutMap& topLayout, const LayoutMap& lowerLayout, const NoneCache& cache, NodeRef ref, NodeRef parent, bool isMergingNode, const FWContainer& lastHandle, FileWriter& out) {
   const IRNode& node = program[ref];
   out << fw::fmt("const bool fresh{} = ", node.legacyId);
   if (!cache.cached) {
      out << "true";
   } else {
      out << "(" << fw::pushSeparator(" || ");
      if (parent.valid())
         out << fw::separator() << fw::fmt("fresh{}", program[parent].legacyId);
      for (NodeRef c : cache.key.at(ref))
         out << fw::separator() << fw::fmt("moved{}", program[c].legacyId);
      out << fw::popSeparator() << ")";
      if (cache.gates.contains(ref))
         for (int g : cache.gates.at(ref))
            out << fw::fmt(" && hs.firstPass{}", g);
   }
   out << ";" << fw::endl()
       << fw::fmt("if (fresh{}) {{", node.legacyId) << fw::endl();
   for (const IU* iu : node.ius)
      out << fw::fmt("auto& {} = iterator.template get<{}>();", iu, pbEnumValue(program[tree.topTree], *iu)) << fw::endl();
   emitPushBack(program, tree, ref, !parent.valid(), lastHandle, out);
   const FWContainer thisHandle = fw::fmt("hs.handle{}", node.legacyId);
   for (NodeRef child : node.children)
      if (!program.translate(child, tree.lowerTree).valid())
         emitReferenceChild(program, res, tree, layout, topLayout, ref, child, NodeRef{}, false, FWContainer("iterator"), thisHandle, out);
   // A subtree behind a chain nobody walks is appended with this node, once per alternative, by the walking append.
   for (NodeRef child : node.children)
      if (isChainWalkedChild(program, tree, topLayout, ref, child))
         emitAppendEmptyTreeNode(program, tree.self, layout, topLayout, lowerLayout, tree.topIter, child, false, false, false, nullptr, res, true, thisHandle, FWContainer("iterator"), out);
   if (node.mergedChild.valid())
      emitReserveAllocationSize(program, tree, topLayout, lowerLayout, tree.topIter, ref, node.mergedChild, out);
   out << "}" << fw::endl();

   for (NodeRef child : node.children)
      if (child != node.mergedChild && !program.translate(child, tree.lowerTree).valid() && program[child].kind != IRNode::Kind::Reference &&
          !isChainWalkedChild(program, tree, topLayout, ref, child))
         emitAppendNodeNone(program, res, tree, layout, topLayout, lowerLayout, cache, child, ref, false, thisHandle, out);
   if (node.mergedChild.valid()) {
      emitAppendNodeNone(program, res, tree, layout, topLayout, lowerLayout, cache, node.mergedChild, ref, isMergingNode, thisHandle, out);
   } else if (isMergingNode) {
      // The pipeline inserts the lower tree only below a node appended in this call: a cache hit has the same join key,
      // so its matches are already there.
      out << fw::fmt("hs.fresh = fresh{};", node.legacyId) << fw::endl()
          << fw::fmt("return {};", thisHandle) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
// The per-node cached append body: which positions moved since the last call, each gated rank's first pass, then the
// nodes.
void emitAppendEmptyTreeNone(const IRProgram& program, const IRResolution& res, const IRTree& tree, const LayoutMap& layout, const LayoutMap& topLayout, const LayoutMap& lowerLayout, bool optionalSlots, FileWriter& out) {
   const NoneCache cache = noneCache(program, res, tree, topLayout, optionalSlots);
   if (cache.cached) {
      for (NodeRef c : cache.positions) {
         declcheck::use(declcheck::Member::HandleSlot, tree.legacyRootId, 0, program[c].legacyId, "GenAppendEmptyTree.cpp's NONE cache");
         declcheck::use(declcheck::Member::GetIterRef, program[tree.topTree].legacyRootId, program[tree.topIter].legacyId, program[c].legacyId, "GenAppendEmptyTree.cpp's NONE cache");
         out << fw::fmt("const bool moved{0} = !(hs.iter{0} == iterator.getiter{0}Ref());", program[c].legacyId) << fw::endl()
             << fw::fmt("hs.iter{0} = iterator.getiter{0}Ref();", program[c].legacyId) << fw::endl();
      }
      // A rank's first pass starts when a rank outside it moves, and ends when the rank itself moves.
      for (int g : cache.gatedRanks) {
         out << fw::fmt("hs.firstPass{} = ", g) << "(" << fw::pushSeparator(" || ");
         for (NodeRef c : cache.positions)
            if (cache.rank.at(c) < g)
               out << fw::separator() << fw::fmt("moved{}", program[c].legacyId);
         out << fw::popSeparator() << ") || (!(" << fw::pushSeparator(" || ");
         for (NodeRef c : cache.positions)
            if (cache.rank.at(c) == g)
               out << fw::separator() << fw::fmt("moved{}", program[c].legacyId);
         out << fw::popSeparator() << fw::fmt(") && hs.firstPass{});", g) << fw::endl();
      }
   }
   emitAppendNodeNone(program, res, tree, layout, topLayout, lowerLayout, cache, tree.root, NodeRef{}, true, fw::nop(), out);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genAppendHandleStorage(const IRProgram& program, const IRResolution& res, TreeRef treeRef, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRTree& topTree = program[tree.topTree];

   out << "struct HandleStorage {" << fw::endl();
   // NONE's cache (emitAppendEmptyTreeNone): whether the last call appended the node the lower tree hangs at, and
   // whether each gated rank is in its first pass.
   if (mode == HTVMode::NONE) {
      out << "bool fresh = false;" << fw::endl();
      const NoneCache cache = noneCache(program, res, tree, res.layout(tree.topTree));
      if (cache.cached)
         for (int g : cache.gatedRanks)
            out << fw::fmt("bool firstPass{} = true;", g) << fw::endl();
   } else {
      // HTV/LAZY: the pipeline tests `fresh` before insertAsChild too; an append that keeps the per-level cache (the
      // per-node one does not apply) never clears it.
      out << "bool fresh = true;" << fw::endl();
      if (const NoneCache cache = noneCache(program, res, tree, res.layout(tree.topTree), topTree.isComposed); cache.cached)
         for (int g : cache.gatedRanks)
            out << fw::fmt("bool firstPass{} = true;", g) << fw::endl();
   }
   if (!topTree.isComposed) {
      genIteratorVars(program, tree.topIter, res.layout(tree.topTree), treeName(topTree), out, tree.legacyRootId);
      out << fw::endl();
   } else {
      // A view top tree: one cache member per node of its structure, whether required or not. `declared` keeps the
      // cache-key slots below from repeating one.
      const LayoutMap& topLayout = res.layout(tree.topTree);
      std::unordered_set<FNode::NodeIdType> declared;
      for (NodeRef ref : topTree.preorder) {
         const IRNode& node = program[ref];
         // The view's own chain root has no ListType: its slot is typed as what getiter<N>Ref() returns, the raw
         // `Entry*`. An inherited ChainList (LAZY) is an ordinary list node of the view.
         if (isViewChainRoot(program, ref)) {
            declared.insert(node.legacyId);
            declcheck::declare(declcheck::Member::HandleSlot, tree.legacyRootId, 0, node.legacyId);
            out << fw::fmt("{}::FactorizedIterator{}::HashtableType::Entry* {} = nullptr;", treeName(topTree), program[tree.topIter].legacyId, iteratorVar(node)) << fw::endl();
            continue;
         }
         // No list type in the top tree's layout (NotEmitted, e.g. a Merged node promoted from a chain root): no slot.
         if (topLayout.at(ref).kind == IRLayout::Kind::NotEmitted) {
            continue;
         }
         declared.insert(node.legacyId);
         declcheck::declare(declcheck::Member::HandleSlot, tree.legacyRootId, 0, node.legacyId);
         out << fw::fmt("{}::{}::Iterator {} = {{}};", treeName(topTree), listTypeName(node), iteratorVar(node)) << fw::endl();
      }
      // Under HTV every position the cache key compares needs a slot, typed by the accessor and wrapped in
      // std::optional, since it need not be default-constructible. An empty optional compares unequal, so the first
      // call creates.
      if (mode != HTVMode::NONE) {
         std::vector<NodeRef> slotNodes;
         for (const auto& [level, key] : htvCacheKeys(program, res, tree, topLayout, mode))
            slotNodes.insert(slotNodes.end(), key.begin(), key.end());
         // The per-node cache compares a NotEmitted node through such a slot as well (noneCache's `optionalSlots`).
         if (const NoneCache cache = noneCache(program, res, tree, topLayout, true); cache.cached)
            for (NodeRef c : cache.positions)
               if (declaresGetIterRef(res, tree.topTree, tree.topIter, c))
                  slotNodes.push_back(c);
         for (NodeRef c : slotNodes)
            if (declared.insert(program[c].legacyId).second) {
               declcheck::declare(declcheck::Member::HandleSlot, tree.legacyRootId, 0, program[c].legacyId);
               declcheck::use(declcheck::Member::GetIterRef, topTree.legacyRootId, program[tree.topIter].legacyId, program[c].legacyId,
                              "GenAppendEmptyTree.cpp's HandleStorage slot type");
               out << fw::fmt("std::optional<decltype(std::declval<{}::FactorizedIterator{}>().get{}Ref())> {};", treeName(topTree), program[tree.topIter].legacyId, iteratorVar(program[c]), iteratorVar(program[c])) << fw::endl();
            }
      }
      out << fw::endl();
   }
   emitAppendHandleStorageBody(program, treeRef, tree.root, out);
   out << "};" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// A Reference node's slot is spliced, not appended to: nothing to reserve, one comment instead.
void emitReserveBody(const IRProgram& program, const LayoutMap& layout, NodeRef ref, FileWriter& out) {
   for (NodeRef child : program[ref].children) {
      const IRNode& childNode = program[child];
      if (childNode.kind == IRNode::Kind::Reference) {
         out << "// reserve not generated for reference nodes." << fw::endl();
         continue;
      }
      // A ChainList (LAZY) adopts one hash chain per element in insertAsChild; there is nothing to reserve, and
      // its children are the lower tree's nodes behind the chain entries, not lists of this tree.
      if (childNode.kind == IRNode::Kind::Index) {
         out << "// reserve not generated for index nodes." << fw::endl();
         continue;
      }
      out << fw::fmt("void reserve({}::Iterator& parentIter, PBEnum{}, size_t size) const {{std::get<{}>(*parentIter).reserve(size);}}",
                     listTypeName(program[ref]), childNode.legacyId, childSlot(program, layout, ref, child))
          << fw::endl();
      emitReserveBody(program, layout, child, out);
   }
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genReserve(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   out << fw::fmt("void reserve(PBEnum{}, size_t size) {{ cl.reserve(size); }}", program[tree.root].legacyId) << fw::endl();
   emitReserveBody(program, layout, tree.root, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genAppendEmptyTree(const IRProgram& program, const IRResolution& res, TreeRef treeRef, const LayoutMap& layout, bool caching, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRTree& topTree = program[tree.topTree];
   const bool tlsBase = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();

   const LayoutMap& topLayout = res.layout(tree.topTree);
   const LayoutMap& lowerLayout = res.layout(tree.lowerTree);

   const FWContainer localParam = tlsBase ? fw::fmt(", {}::{}::reference local", treeName(tree), listTypeName(program[tree.root])) : fw::nop();
   const FWContainer hsParam = caching ? fw::fmt(", HandleStorage& hs") : fw::nop();

   // The pipeline calls `appendEmptyTreeHTV` when the top tree is a view under HTV/LAZY, by name.
   const bool htvNamed = mode != HTVMode::NONE && topTree.isComposed;
   // HTV/LAZY use NONE's per-node cache wherever it applies: it appends each node once and gates sibling lists and the
   // pipeline's insertAsChild by `fresh`. The per-level cache below keys a level together with its non-merged children,
   // so it appends a root again for every match of a required child.
   const bool perNode = caching && (mode == HTVMode::NONE || noneCache(program, res, tree, topLayout, topTree.isComposed).cached);
   // Non-const `iterator` under a view: a chain walk begins the owner cursor through it, which moves `lower`.
   out << fw::fmt("auto {}({}{}::FactorizedIterator{} iterator{}{}) {{", htvNamed ? "appendEmptyTreeHTV" : "appendEmptyTree", htvNamed ? fw::nop() : FWContainer("const "), treeName(topTree), program[tree.topIter].legacyId, localParam, hsParam) << fw::endl()
       << fw::condition(caching && !perNode, "bool useCached = true;") << fw::endl_non_empty()
       << fw::condition(!caching, "HandleStorage hs;") << fw::endl_non_empty()
       << "[[maybe_unused]] size_t size2reserve = 1;" << fw::endl()
       << "auto& container = *this;" << fw::endl();

   if (perNode) {
      emitAppendEmptyTreeNone(program, res, tree, layout, topLayout, lowerLayout, mode != HTVMode::NONE && topTree.isComposed, out);
      out << "}" << fw::endl();
      return;
   }
   const HTVCacheKeys keys = htvNamed && caching ? htvCacheKeys(program, res, tree, topLayout, mode) : HTVCacheKeys{};
   emitAppendEmptyTreeNode(program, treeRef, layout, topLayout, lowerLayout, tree.topIter, tree.root, true, true, caching, htvNamed && caching ? &keys : nullptr, res, true, fw::nop(), FWContainer("iterator"), out);

   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
