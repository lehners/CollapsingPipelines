#include "factDB/newftree/ir/ResolveViewCursors.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include <cassert>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// Threaded top-down: a node sees its ancestor's values, updated after its own classification. As ResolveLayout.cpp's
// ViewState, except that an Index node starts no composed subtree here (see walk).
struct State {
   bool isReferencedSubtree = false;
   bool composedSubtree = false;
};
// ---------------------------------------------------------------------------------------------------
void setAxes(IRCursor& cursor, CursorShape shape, CursorSource source, Stepping stepping, Ownership ownership,
             Deferred deferred = Deferred::No) {
   cursor.shape = shape;
   cursor.source = source;
   cursor.stepping = stepping;
   cursor.ownership = ownership;
   cursor.deferred = deferred;
}
void setNoCursor(IRCursor& cursor, Deferred deferred) {
   setAxes(cursor, CursorShape::None, CursorSource::None, Stepping::None, Ownership::Private, deferred);
}
// ---------------------------------------------------------------------------------------------------
IRCursor resolveOne(const IRProgram& program, IterRef iterRef, const IRTree& tree, const LayoutMap& layout,
                    NodeRef ref, const State& state) {
   const IRNode& node = program[ref];

   IRCursor cursor;
   cursor.node = ref;
   cursor.parent = node.parent;
   cursor.owner = iterRef;

   // The chain root `ref` aliases (this view's own, or another view's through Reference hops), if any. Only this
   // view's own chain counts: an inherited ChainList (LAZY) is an ordinary list node of its before-tree here.
   const bool viewChainRoot = isViewChainRoot(program, ref);
   const bool chainWrapped = !viewChainRoot && layout.at(ref).chainRoot.valid();
   // A chain wrap without storage of its own: forwarded through upper/lower, or deferred from the lower side.
   // Provenance alone (chainWrapped) is not enough, since a promoted node can carry it while having real storage.
   const bool wrapsChainRootDirectly = layout.at(ref).wrapsChainRoot;

   // Inside a composed subtree every node is deferred, except a chain wrap, which the branches below build. No
   // finer rule is verified against compiled output there.
   if (!chainWrapped && state.composedSubtree) {
      setNoCursor(cursor, Deferred::NestedComposed);
      return cursor;
   }

   // The view's chain root: when this iterator requires it, the enclosing operator++ walks the chain and there is no
   // cursor (case 1); otherwise a ChainRoot cursor steps it (case 2). Checked before `ref == tree.insertedNode` below,
   // which would misroute it to LowerRoot.
   if (viewChainRoot) {
      if (isNodeRequired(program, iterRef, ref)) {
         setNoCursor(cursor, Deferred::No);
      } else {
         setAxes(cursor, CursorShape::Chain, CursorSource::EnclosingIterator, Stepping::Own, Ownership::Owner);
      }
      return cursor;
   }

   const Half half = program.halfOf(tree.self, ref);
   const bool isUpperTree = half.upper;
   cursor.isUpperTree = isUpperTree;

   // A chain wrap without storage of its own, reached from the lower side: no cursor shape covers it, deferred. Gated
   // on storage, not on chainWrapped: a lower-side child of an Index node with real storage is an ordinary Reference
   // below.
   if (wrapsChainRootDirectly && !isUpperTree) {
      setNoCursor(cursor, Deferred::LowerChainWrap);
      return cursor;
   }

   // `flat`: the position is fixed by the merge inputs' iterators (IRLayout::pinned). A second, private cursor over
   // such a node would double-drive it.
   const bool flat = layout.at(ref).pinned;
   const bool required = isNodeRequired(program, iterRef, ref);

   // The node's naming identity in the before-tree: its layout alias, or for a NotEmitted node (no alias) its
   // `translate`d counterpart, since a node reached through an upper composed tree is renumbered there.
   const auto beforeNode = [&]() -> NodeRef {
      if (layout.at(ref).kind == IRLayout::Kind::NotEmitted) {
         const NodeRef translated = program.translate(ref, half.tree);
         return translated.valid() ? translated : ref;
      }
      assert(!layout.at(ref).refs.empty());
      return layout.at(ref).refs.front();
   };
   // The navigation identity (IRCursor::beforeNodeInTree), always translated. No counterpart throws: falling back
   // to the naming identity would make every before-tree lookup miss silently.
   const auto beforeNodeInTree = [&]() -> NodeRef {
      const NodeRef translated = program.translate(ref, half.tree);
      if (!translated.valid())
         throw std::logic_error("ResolveViewCursors: node " + std::to_string(node.legacyId) + " of FactorizedTable" +
                                std::to_string(tree.legacyRootId) + " has no counterpart in its " + half.member() + " half FactorizedTable" +
                                std::to_string(program[half.tree].legacyRootId) +
                                " (no pivot, or the pivot is absent there)");
      return translated;
   };

   if (isUpperTree && flat) {
      setAxes(cursor, CursorShape::Fixed, CursorSource::EnclosingIterator, Stepping::None, Ownership::Pinned);
   } else if (isUpperTree && required) {
      setAxes(cursor, CursorShape::Adopted, CursorSource::OtherTreeCursor, Stepping::Own, Ownership::Private);
      cursor.beforeIter = half.iter;
      cursor.beforeNode = beforeNode();
      cursor.beforeNodeInTree = beforeNodeInTree();
   } else if (isUpperTree) {
      cursor.beforeIter = half.iter;
      cursor.beforeNode = beforeNode();
      cursor.beforeNodeInTree = beforeNodeInTree();
      cursor.wrapsChainRoot = wrapsChainRootDirectly;
      setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::Forwarded,
              wrapsChainRootDirectly ? Ownership::Rider : Ownership::Pinned);
   } else if (ref == tree.insertedNode) {
      setAxes(cursor, CursorShape::Fixed, CursorSource::EnclosingIterator, Stepping::Sentinel, Ownership::Owner);
   } else if (flat) {
      setAxes(cursor, CursorShape::Fixed, CursorSource::EnclosingIterator, Stepping::None, Ownership::Pinned);
   } else if (required) {
      setAxes(cursor, CursorShape::Adopted, CursorSource::OtherTreeCursor, Stepping::Own, Ownership::Private);
      cursor.beforeIter = half.iter;
      cursor.beforeNode = beforeNode();
      cursor.beforeNodeInTree = beforeNodeInTree();
   } else if (state.isReferencedSubtree) {
      cursor.beforeIter = half.iter;
      cursor.beforeNode = beforeNode();
      cursor.beforeNodeInTree = beforeNodeInTree();
      cursor.wrapsChainRoot = wrapsChainRootDirectly;
      setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::Forwarded,
              wrapsChainRootDirectly ? Ownership::Rider : Ownership::Pinned);
   } else if (node.kind == IRNode::Kind::Reference) {
      cursor.beforeIter = half.iter;
      cursor.beforeNode = beforeNode();
      cursor.beforeNodeInTree = beforeNodeInTree();
      cursor.wrapsChainRoot = wrapsChainRootDirectly;
      setAxes(cursor, CursorShape::Ref, CursorSource::OtherTreeCursor, Stepping::Forwarded,
              wrapsChainRootDirectly ? Ownership::Rider : Ownership::Pinned);
   } else {
      setNoCursor(cursor, Deferred::FreshNoSlots);
   }

   // The navigation identity must live in the tree of its iterator, or the lookups it exists for cannot match.
   assert(!cursor.beforeNodeInTree.valid() || cursor.beforeNodeInTree.owner() == cursor.beforeIter.owner());
   // Both identities must name the same declaration: emitters spell the member by `beforeNode`'s legacyId but look
   // up how the before-tree built it by `beforeNodeInTree`. A mismatch would describe one cursor and name another.
   if (cursor.beforeIter.valid() && cursor.beforeNode.valid() && cursor.beforeNodeInTree.valid() &&
       program[cursor.beforeNode].legacyId != program[cursor.beforeNodeInTree].legacyId)
      throw std::logic_error("ResolveViewCursors: node " + std::to_string(node.legacyId) + " of FactorizedTable" +
                             std::to_string(tree.legacyRootId) + " spells its before-tree member as " +
                             std::to_string(program[cursor.beforeNode].legacyId) + " but looks it up as " +
                             std::to_string(program[cursor.beforeNodeInTree].legacyId) + " (FactorizedTable" +
                             std::to_string(program[cursor.beforeIter.owner()].legacyRootId) + ")");
   return cursor;
}
// ---------------------------------------------------------------------------------------------------
void walk(const IRProgram& program, IterRef iterRef, const IRTree& tree, const LayoutMap& layout, NodeRef ref,
          State state, std::vector<IRCursor>& out) {
   const IRNode& node = program[ref];
   out.push_back(resolveOne(program, iterRef, tree, layout, ref, state));

   // The child-state transition of ResolveLayout.cpp's resolveView, except for chain wraps and Index nodes (see below).
   const bool haveCollected = !node.collectedNodes.empty();
   // As in resolveOne: a chain wrap escapes the NestedComposed deferral, and so must its children.
   const bool viewChainRoot = isViewChainRoot(program, ref);
   const bool chainWrapped = !viewChainRoot && layout.at(ref).chainRoot.valid();
   State child = state;
   // An inherited ChainList takes the Merged case, as resolveView's mirror of this switch does.
   switch (node.kind == IRNode::Kind::Index && !viewChainRoot ? IRNode::Kind::Merged : node.kind) {
      case IRNode::Kind::Merged:
         // A chain wrap does not start a composed subtree for its children.
         child.composedSubtree = state.composedSubtree ||
            // promoted from a view's chain root; one collected from an inherited ChainList (LAZY) is a plain list node
            (haveCollected && isViewChainRoot(program, node.collectedNodes.front()) && !chainWrapped);
         break;
      case IRNode::Kind::Reference:
         child.isReferencedSubtree = true;
         child.composedSubtree = state.composedSubtree;
         break;
      case IRNode::Kind::Index:
         child.isReferencedSubtree = true;
         // Unlike ResolveLayout.cpp, no composed subtree here: in this resolver that is a total deferral, and a child
         // of an Index node whose data lives in a real tree is an ordinary Reference.
         break;
      case IRNode::Kind::Owning:
         break; // a view has no Owning node
   }

   for (NodeRef c : node.children)
      walk(program, iterRef, tree, layout, c, child, out);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
IRCursorPlan factDB::ir::resolveViewCursors(const IRProgram& program, IterRef iterRef, const LayoutMap& layout) {
   // No mode: views treat LAZY like HTV (viewsUseHTVChains), and every mode-dependent fact, the chain record
   // included, comes from `layout`. LAZY's ChainList exists only in real trees, which ResolveCursors.cpp resolves.

   const IRTree& tree = program[iterRef.owner()];
   assert(tree.isComposed && "real trees walk ResolveCursors.cpp's own classification, not this one");

   IRCursorPlan plan;
   plan.iter = iterRef;
   walk(program, iterRef, tree, layout, tree.root, State{}, plan.cursors);
   return plan;
}
// ---------------------------------------------------------------------------------------------------
