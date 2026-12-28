#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/ir/IRCursor.hpp"
#include "factDB/newftree/ir/IRLayout.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// One memo for resolveLayout, resolveViewCursors and resolveCursors over a query's emission: emitters ask a
/// neighbouring tree's resolution many times, nested across merges. All three resolvers are pure functions of
/// (program, tree or iterator, mode); lowering only appends trees, so an entry stays valid as later roots are lowered.
class IRResolution {
   public:
   IRResolution(const IRProgram& program_, HTVMode mode_) : prog(&program_), htvMode(mode_) {}

   [[nodiscard]] const IRProgram& program() const { return *prog; }
   [[nodiscard]] HTVMode mode() const { return htvMode; }

   /// `resolveLayout(program, tree, mode)`, computed at most once per tree.
   [[nodiscard]] const LayoutMap& layout(TreeRef tree) const;

   /// Whether `tree` is a view whose own lower position is chain-backed (IRLayout::viewChainPosition of its
   /// insertedNode).
   [[nodiscard]] bool isChainBacked(const IRTree& tree) const {
      return tree.insertedNode.valid() && layout(tree.self).at(tree.insertedNode).viewChainPosition;
   }

   /// `resolveViewCursors(program, iter, layout(iter.owner()))`, computed at most once per iterator. The iterator's
   /// tree must be composed.
   [[nodiscard]] const IRCursorPlan& viewCursors(IterRef iter) const;

   /// `resolveCursors(program, iter, layout(iter.owner()), mode)`, at most once per real-tree iterator, plus each
   /// chain borrow's IRCursor::chainCtor.
   [[nodiscard]] const IRCursorPlan& realCursors(IterRef iter) const;

   /// `beforeNode`'s cursor as its own (composed) tree resolved it; nullopt for a real tree. Pass the navigation
   /// identity (IRCursor::beforeNodeInTree), never the naming one, which inside a Reference subtree is this tree's.
   [[nodiscard]] std::optional<IRCursor> beforeCursorStrict(IterRef beforeIter, NodeRef beforeNode) const;

   /// The nodes a view iterator declares a get<Attribute>() for, decided by GenView.cpp's walk and stored here (gen/
   /// sits above ir/), so a view forwarding into another view asks instead of assuming. nullptr until stored.
   [[nodiscard]] const std::unordered_set<NodeRef>* viewDeclaredGets(IterRef iter) const {
      const auto it = declaredGets.find(iter);
      return it == declaredGets.end() ? nullptr : &it->second;
   }
   const std::unordered_set<NodeRef>& storeViewDeclaredGets(IterRef iter, std::unordered_set<NodeRef> nodes) const {
      return declaredGets.insert_or_assign(iter, std::move(nodes)).first->second;
   }

   /// Whether the hashtable `build` fills keeps its entries' own counts in their size slot: some real-tree iterator on
   /// a ChainList over it memoizes them there (cachesSubtreeCount). Otherwise the head entry's slot may hold the whole
   /// chain's sum; one hashtable cannot hold both. Computed once per query.
   [[nodiscard]] bool chainEntriesKeepOwnCount(IterRef build) const;

   /// FACTDB_IR_VERIFY only: notes `who` as an owner of the chain `walked` names, for the `[ir.chainOwners]` count.
   void noteChainOwner(const WalkedChain& walked, const std::string& who) const;

   private:
   const IRProgram* prog;
   HTVMode htvMode;
   mutable std::unordered_map<TreeRef, LayoutMap> layouts;
   mutable std::unordered_map<IterRef, IRCursorPlan> plans;
   mutable std::unordered_map<IterRef, IRCursorPlan> realPlans;
   mutable std::unordered_map<IterRef, std::unordered_set<NodeRef>> declaredGets;
   mutable std::optional<std::unordered_set<IterRef>> entryCountingBuilds;
};
// ---------------------------------------------------------------------------------------------------
/// FACTDB_IR_VERIFY only: reports the chain owners noted during one query's emission (noteChainOwner) and forgets them.
void endQueryChainOwners();
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
