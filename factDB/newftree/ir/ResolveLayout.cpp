#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/newftree/FIterator.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/generator/fnode/ListTypes.hpp" // sharesBottomInsertLists
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include <algorithm>
#include <cassert>
#include <optional>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
IRLayout::Slots factDB::ir::resolveSlots(const IRNode& node) {
   IRLayout::Slots slots;
   slots.hasSize = SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get();
   const bool iusFirst = SettingBase::getSetting<bool>("codegen.factorized.iusFirst")->get();

   const auto base = static_cast<uint32_t>(slots.hasSize ? 1 : 0);
   const auto iuBase = iusFirst ? base : base + static_cast<uint32_t>(node.children.size());
   const auto childBase = iusFirst ? base + static_cast<uint32_t>(node.ius.size()) : base;

   for (uint32_t i = 0; i != node.ius.size(); ++i)
      slots.ius.push_back(iuBase + i);
   for (uint32_t i = 0; i != node.children.size(); ++i)
      slots.children.push_back(childBase + i);
   return slots;
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
/// State inherited top-down: a node sees its ancestor's values, updated after its own layout is decided.
struct ViewState {
   bool isReferencedSubtree = false;
   bool composedSubtree = false;
   bool insideHTVChain = false; ///< the view's own chain root and everything below it: alternatives, never pinned
};
// ---------------------------------------------------------------------------------------------------
/// The Index node a real tree's Reference ends at, followed through the merge halves; invalid when it ends anywhere
/// else. Such a Reference holds the same chain, as a ChainList. Under LAZY the walk also goes through views (their own
/// and inherited chains, nodes without storage of their own); HTV makes such nodes owned instead.
NodeRef referencedChainList(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode) {
   TreeRef currentTree = tree.self;
   NodeRef currentRef = ref;
   const auto inheritedChainList = [&] {
      return program[currentRef].kind == IRNode::Kind::Index && program[currentTree].isComposed && !isViewChainRoot(program, currentRef);
   };
   const auto viewPosition = [&] {
      return mode == HTVMode::LAZY && currentRef != ref && program[currentTree].isComposed && program[currentRef].kind != IRNode::Kind::Index &&
         !hasOwnStorage(program, program[currentTree], currentRef, mode);
   };
   while (program[currentRef].kind == IRNode::Kind::Reference || inheritedChainList() || viewPosition()) {
      const IRTree& cur = program[currentTree];
      if (!cur.wasMerged)
         return {};
      const NodeRef translated = program.stepDown(currentTree, currentRef);
      if (!translated.valid() || (program[translated.owner()].isComposed && mode != HTVMode::LAZY))
         return {};
      currentTree = translated.owner();
      currentRef = translated;
   }
   // The loop ends at a real tree's Index node or at a view's own chain (the walk passes inherited ones).
   if (currentRef == ref || program[currentRef].kind != IRNode::Kind::Index)
      return {};
   return currentRef;
}
// ---------------------------------------------------------------------------------------------------
/// What each merge input's iterator pins in its own tree (`getTransitiveAvailableNodes(mode, iterator)` of topIter
/// in the top tree, of lowerIter in the lower tree), as legacy ids of that tree's nodes.
struct PinnedByHalves {
   std::unordered_set<size_t> top, lower;

   PinnedByHalves(const IRProgram& program, const IRTree& tree, HTVMode mode) {
      const auto pinnedIn = [&](TreeRef t, IterRef it) {
         if (!t.valid() || !it.valid() || program[t].origin == nullptr || program[it].origin == nullptr)
            return std::unordered_set<size_t>{};
         return program[t].origin->getTransitiveAvailableNodes(mode, program[it].origin);
      };
      top = pinnedIn(tree.topTree, tree.topIter);
      lower = pinnedIn(tree.lowerTree, tree.lowerIter);
   }
   /// For a node wrapping another view's chain root: whether the (composed) half it comes from already walks that chain
   /// one row at a time -- its merge iterator requires the counterpart, or the counterpart is pinned in the half's
   /// layout. A second cursor over such a chain double-drives it.
   [[nodiscard]] bool walkedByHalf(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode) const {
      const Half half = program.halfOf(tree.self, ref);
      const TreeRef halfTree = half.tree;
      const IterRef halfIter = half.iter;
      if (!halfTree.valid() || !halfIter.valid() || !program[halfTree].isComposed)
         return false;
      const NodeRef counterpart = program.translate(ref, halfTree);
      if (!counterpart.valid())
         return false;
      if (!isViewChainRoot(program, counterpart) && isNodeRequired(program, halfIter, counterpart))
         return true;
      std::optional<LayoutMap>& halfLayout = half.upper ? topLayout : lowerLayout;
      if (!halfLayout)
         halfLayout = resolveLayout(program, halfTree, mode); // merge inputs have lower indices: terminates
      const auto it = halfLayout->find(counterpart);
      return it != halfLayout->end() && it->second.pinned;
   }
   /// Whether the half `ref` comes from holds a position of it: its merge iterator requires the counterpart, or a
   /// composed half's layout pins it. The union-find behind `contains` is wider: it also sees a node of which the half
   /// only hands out the whole list.
   [[nodiscard]] bool positionedByHalf(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode) const {
      const Half half = program.halfOf(tree.self, ref);
      if (!half.tree.valid() || !half.iter.valid())
         return false;
      const NodeRef counterpart = program.translate(ref, half.tree);
      if (!counterpart.valid())
         return false;
      if (isNodeRequired(program, half.iter, counterpart))
         return true;
      if (!program[half.tree].isComposed)
         return false;
      std::optional<LayoutMap>& halfLayout = half.upper ? topLayout : lowerLayout;
      if (!halfLayout)
         halfLayout = resolveLayout(program, half.tree, mode); // merge inputs have lower indices: terminates
      const auto it = halfLayout->find(counterpart);
      return it != halfLayout->end() && it->second.pinned;
   }
   /// Whether `ref` holds alternatives as a whole wherever its position is not held: a Reference (a referenced subtree)
   /// on the way down to the real tree storing it, or a ChainList there (LAZY). Only for such a node does the union
   /// behind `contains` overstate a position (positionedByHalf); a plain list node pinned by it is one row.
   [[nodiscard]] static bool holdsAlternatives(const IRProgram& program, const IRTree& tree, NodeRef ref, HTVMode mode) {
      TreeRef t = tree.self;
      NodeRef n = ref;
      while (n.valid() && program[t].isComposed) {
         if (program[n].kind == IRNode::Kind::Reference)
            return true;
         const Half half = program.halfOf(t, n);
         if (!half.tree.valid())
            return false;
         n = program.translate(n, half.tree);
         t = half.tree;
      }
      if (!n.valid())
         return false;
      if (program[n].kind == IRNode::Kind::Reference)
         return true;
      const LayoutMap real = resolveLayout(program, t, mode);
      const auto it = real.find(n);
      return it != real.end() && it->second.kind == IRLayout::Kind::ChainList;
   }
   mutable std::optional<LayoutMap> topLayout, lowerLayout; ///< resolved lazily, for chain-wrapping nodes and positionedByHalf

   /// `ref` (a node of the view tree) is pinned by the iterator of whichever half it comes from.
   [[nodiscard]] bool contains(const IRProgram& program, const IRTree& tree, NodeRef ref) const {
      const NodeRef inTop = program.translate(ref, tree.topTree);
      if (inTop.valid() && top.contains(program[inTop].legacyId))
         return true;
      const NodeRef inLower = program.translate(ref, tree.lowerTree);
      return inLower.valid() && lower.contains(program[inLower].legacyId);
   }
};
// ---------------------------------------------------------------------------------------------------
void resolveView(const IRProgram& program, const IRTree& tree, const PinnedByHalves& pinnedByHalves,
                 const std::unordered_set<size_t>& chainFlatNodes, const std::unordered_set<size_t>& transitiveAvailableNodes,
                 NodeRef ref, ViewState state, HTVMode mode, LayoutMap& out) {
   const IRNode& node = program[ref];
   // Only the view's own chain: an inherited ChainList (LAZY) is a list node of its real before-tree.
   const bool viewChainRoot = isViewChainRoot(program, ref);
   const bool insideHTVChain = state.insideHTVChain || (viewChainRoot && viewsUseHTVChains(mode));

   // The node the alias is spelled with: inside a reference subtree its own id, otherwise the node one merge back.
   // findWrappedHTVChainRoot picks its node by the same rule.
   const bool haveCollected = !node.collectedNodes.empty();
   const NodeRef named = state.isReferencedSubtree || !haveCollected ? ref : node.collectedNodes.front();

   // Whether the node aliases another view's chain root and has no storage of its own.
   const NodeRef wrappedChainRoot = viewsUseHTVChains(mode) && !viewChainRoot ? findWrappedHTVChainRoot(program, tree, ref, state.isReferencedSubtree) : NodeRef{};
   const bool wrapsChainRootHere = wrappedChainRoot.valid() && !hasOwnStorage(program, tree, ref, mode);
   // A node holding alternatives (holdsAlternatives) is pinned by a half only where the half holds a position of it
   // (positionedByHalf); the same for transitiveAvailable below, which answers from the same union.
   const bool unpositioned = PinnedByHalves::holdsAlternatives(program, tree, ref, mode) && !pinnedByHalves.positionedByHalf(program, tree, ref, mode);
   const bool pinnedByHalf = pinnedByHalves.contains(program, tree, ref) && !unpositioned;

   IRLayout layout;
   // The chain record: see IRLayout::chainRoot/chainWalker.
   layout.chainRoot = !viewsUseHTVChains(mode) ? NodeRef{} : viewChainRoot ? ref :
                                                                             wrappedChainRoot;
   if (layout.chainRoot.valid()) {
      layout.chainLive = isChainLiveFrom(program, tree.self, layout.chainRoot);
      layout.chainWalker = isChainRootRequiredByOwnTree(program, layout.chainRoot) ? IRLayout::ChainWalker::OwnTree :
         !viewChainRoot && pinnedByHalves.walkedByHalf(program, tree, ref, mode)   ? IRLayout::ChainWalker::Half :
                                                                                     IRLayout::ChainWalker::Nobody;
   }
   // Case 1: the wrapped chain is walked one row at a time -- by its own tree's iterator, or by the half this node
   // comes from -- so the position is a single row. Case 2: nobody walks it; a set of alternatives.
   const bool wrapIsWalked = wrapsChainRootHere && layout.chainWalker != IRLayout::ChainWalker::Nobody;
   // See IRLayout::pinned. The union-find sees requirements, not hash chains: inside the view's own chain, or
   // wrapping a case-2 chain, a position is a set of alternatives however pinned its IU looks.
   layout.pinned = pinnedByHalf && !insideHTVChain && (!wrapsChainRootHere || wrapIsWalked);
   layout.wrapsChainRoot = wrapsChainRootHere;
   layout.chainFlat = chainFlatNodes.contains(node.legacyId);
   // See IRLayout::transitiveAvailable: "is there a before-tree value to forward", not "is this a single row".
   layout.transitiveAvailable = transitiveAvailableNodes.contains(node.legacyId) && !unpositioned;
   if (viewChainRoot) {
      // The view's own chain position: it lives as ht/lower/lowerBegin on the view's iterator (genViewIteratorStruct),
      // not as a list, so no ListType. NONE has no Index node in a view (FTree.cpp's mergeTrees).
      if (!viewsUseHTVChains(mode))
         throw std::logic_error("resolveLayout of view FactorizedTable" + std::to_string(tree.legacyRootId) + ": Index node " +
                                std::to_string(node.legacyId) + " in a view without hash chains");
      layout.kind = IRLayout::Kind::NotEmitted;
      layout.viewChainPosition = true;
   } else if (wrapsChainRootHere) {
      // Wraps another view's chain root, which has no ListType either: nothing to alias.
      layout.kind = IRLayout::Kind::NotEmitted;
   } else if (!state.composedSubtree && pinnedByHalf && !state.isReferencedSubtree && haveCollected) {
      // An IteratorWrapper over the pinned before-position; the chain cases are handled above.
      layout.kind = IRLayout::Kind::ViewCursor;
      layout.refs = node.collectedNodes; // a tuple of cursors when the node collapsed several nodes
      layout.typedAgainst = program.owningHalf(tree.self, state.isReferencedSubtree ? ref : node.collectedNodes.front());
   } else if (!state.composedSubtree) {
      layout.kind = IRLayout::Kind::ViewAlias;
      layout.refs = {named};
      layout.typedAgainst = program.owningHalf(tree.self, named);
   } else if (state.isReferencedSubtree || node.collectedNodes.size() == 1) {
      // Inside a reference subtree the node has exactly one before-position whatever its collected nodes say: they are
      // the referenced tree's merge history, not this view's inputs.
      layout.kind = IRLayout::Kind::ViewCursor;
      layout.refs = {named};
      layout.typedAgainst = program.owningHalf(tree.self, named);
   } else {
      layout.kind = IRLayout::Kind::NotEmitted;
   }
   out.emplace(ref, std::move(layout));

   // The child state. An inherited ChainList takes the Merged case; only the view's own chain is an Index here.
   ViewState child = state;
   child.insideHTVChain = insideHTVChain;
   switch (node.kind == IRNode::Kind::Index && !viewChainRoot ? IRNode::Kind::Merged : node.kind) {
      case IRNode::Kind::Merged:
         child.composedSubtree = state.composedSubtree ||
            // promoted from a view's chain root; one collected from an inherited ChainList is an ordinary list node
            (haveCollected && isViewChainRoot(program, node.collectedNodes.front()));
         break;
      case IRNode::Kind::Reference:
         child.isReferencedSubtree = true;
         child.composedSubtree = state.composedSubtree;
         break;
      case IRNode::Kind::Index:
         child.isReferencedSubtree = true;
         child.composedSubtree = true;
         break;
      case IRNode::Kind::Owning:
         break; // a view has no Owning node
   }

   for (NodeRef c : node.children)
      resolveView(program, tree, pinnedByHalves, chainFlatNodes, transitiveAvailableNodes, c, child, mode, out);
}
// ---------------------------------------------------------------------------------------------------
/// Whether `ref` lies below a storage boundary of real tree `tree`: a Reference, or an Index node (LAZY), below which
/// the nodes are an earlier tree's storage that this tree only spells (GenPushBack.cpp's crossesIntoReference).
bool belowStorageBoundary(const IRProgram& program, const IRTree& tree, NodeRef ref) {
   for (NodeRef p = program[ref].parent; p.valid(); p = program[p].parent)
      if (program[p].kind == IRNode::Kind::Reference || (program[p].kind == IRNode::Kind::Index && !tree.isComposed))
         return true;
   return false;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `ref`'s storage is a bottom insert's list shared per join key (IRLayout::sharedPerKey): the inserted node of
/// the bottom insert that built `treeRef`, or a node whose counterpart in an earlier tree is one. Every tree that
/// spells that storage's type must spell the shared one: a view for all its nodes, a real tree below a storage
/// boundary.
bool sharedBottomInsertStorage(const IRProgram& program, TreeRef treeRef, NodeRef ref) {
   const IRTree& tree = program[treeRef];
   if (tree.bottomInsert && ref == tree.insertedNode)
      return true;
   if (!tree.wasMerged || !(tree.isComposed || belowStorageBoundary(program, tree, ref)))
      return false;
   const NodeRef down = program.stepDown(treeRef, ref);
   return down.valid() && sharedBottomInsertStorage(program, down.owner(), down);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
LayoutMap factDB::ir::resolveLayout(const IRProgram& program, TreeRef treeRef, HTVMode mode) {
   const IRTree& tree = program[treeRef];
   LayoutMap out;
   out.reserve(tree.nodes.size());

   if (tree.isComposed) {
      const PinnedByHalves pinnedByHalves(program, tree, mode);
      // See IRLayout::chainFlat / transitiveAvailable. Tree level, no iterator: one of the view's own iterators would
      // make its own required nodes look fixed.
      const std::unordered_set<size_t> chainFlatNodes = tree.origin != nullptr ? tree.origin->getChainFlatNodes(mode) : std::unordered_set<size_t>{};
      const std::unordered_set<size_t> transitiveAvailableNodes =
         tree.origin != nullptr ? tree.origin->getTransitiveAvailableNodes(mode) : std::unordered_set<size_t>{};
      resolveView(program, tree, pinnedByHalves, chainFlatNodes, transitiveAvailableNodes, tree.root, ViewState{}, mode, out);
   } else {
      const bool shareBottomInsertLists = sharesBottomInsertLists();
      // A real tree: every node owns its list, except an Index node (only under LAZY, FTree.cpp's mergeTrees) and a
      // Reference onto one, which are ChainLists.
      for (NodeRef ref : tree.preorder) {
         IRLayout layout;
         if (program[ref].kind == IRNode::Kind::Index) {
            layout.kind = IRLayout::Kind::ChainList;
         } else if (const NodeRef target = program[ref].kind == IRNode::Kind::Reference ? referencedChainList(program, tree, ref, mode) : NodeRef{}; target.valid()) {
            // A Reference to a ChainList holds the same chain: ChainList::merge adopts the referenced head.
            layout.kind = IRLayout::Kind::ChainList;
            layout.refs = {target};
         } else {
            layout.kind = IRLayout::Kind::OwnedList;
            layout.slots = resolveSlots(program[ref]);
            layout.sharedPerKey = shareBottomInsertLists && sharedBottomInsertStorage(program, treeRef, ref);
         }
         out.emplace(ref, std::move(layout));
      }
   }
   return out;
}
// ---------------------------------------------------------------------------------------------------
uint32_t factDB::ir::childSlot(const IRProgram& program, const LayoutMap& layout, NodeRef parent, NodeRef child) {
   const auto& children = program[parent].children;
   const auto idx = static_cast<size_t>(std::find(children.begin(), children.end(), child) - children.begin());
   const auto& slots = layout.at(parent).slots.children;
   if (idx >= slots.size())
      throw std::logic_error("childSlot: node " + std::to_string(program[child].legacyId) + " has no slot in parent " +
                             std::to_string(program[parent].legacyId) + " (a ChainList, or not its child)");
   return slots[idx];
}
// ---------------------------------------------------------------------------------------------------
