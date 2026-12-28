#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRChainRecord.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveCursors.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/newftree/ir/ResolveViewCursors.hpp"
#include "factDB/newftree/ir/VerifyEnabled.hpp"
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
/// Guards the `// not generated yet` paths: a cursor with `deferred != Deferred::No` gets no `Iterate<N>`, which is
/// harmless only while nothing reads it. A node its iterator requires is always read, so `required` must stay 0 and
/// each hit is printed. Under FACTDB_IR_VERIFY only, as the other `[ir.*]` counters.
struct DeferredStats {
   size_t plans = 0; ///< cursor plans resolved (each iterator once per IRResolution)
   size_t deferred = 0; ///< cursors left as `// not generated yet`
   size_t required = 0; ///< of those, nodes the iterator requires
   ~DeferredStats() {
      if (plans != 0)
         std::cout << "[ir.deferred] plans: " << plans << ", deferred cursors: " << deferred
                   << ", required: " << required << std::endl;
   }
};
DeferredStats deferredStats;
/// `[ir.chainOwners]`: a view chain has one owner per query, a Persistent cursor or an append/insert walk. The sole-owner
/// check at generation (requireSoleChainOwner) sees only the views between an owner and its chain; this sees the whole
/// query, downstream views included. `failed` counts chains with a second owner; each is printed with its owners.
struct ChainOwnerStats {
   size_t chains = 0, shared = 0;
   std::map<std::string, std::set<std::string>> owners;
   void flush() {
      for (const auto& [chain, who] : owners) {
         ++chains;
         if (who.size() < 2)
            continue;
         ++shared;
         std::cerr << "[ir.chainOwners] second owner of " << chain << ":";
         for (const std::string& o : who)
            std::cerr << " [" << o << "]";
         std::cerr << std::endl;
      }
      owners.clear();
   }
   ~ChainOwnerStats() {
      flush();
      if (chains != 0)
         std::cout << "[ir.chainOwners] chains checked: " << chains << ", failed: " << shared << std::endl;
   }
};
ChainOwnerStats chainOwnerStats;
// ---------------------------------------------------------------------------------------------------
const char* deferredName(Deferred d) {
   switch (d) {
      case Deferred::No: return "No";
      case Deferred::FreshNoSlots: return "FreshNoSlots";
      case Deferred::NestedComposed: return "NestedComposed";
      case Deferred::LowerChainWrap: return "LowerChainWrap";
   }
   return "?";
}
// ---------------------------------------------------------------------------------------------------
const IRCursorPlan& countDeferred(const IRProgram& program, const IRCursorPlan& plan) {
   if (!verifyEnabled())
      return plan;
   ++deferredStats.plans;
   for (const IRCursor& c : plan.cursors) {
      if (c.deferred == Deferred::No)
         continue;
      ++deferredStats.deferred;
      if (isNodeRequired(program, plan.iter, c.node)) {
         ++deferredStats.required;
         std::cerr << "[ir.deferred] required node " << program[c.node].legacyId << " of FactorizedTable"
                   << program[plan.iter.owner()].legacyRootId << "::FactorizedIterator" << program[plan.iter].legacyId
                   << " is deferred (" << deferredName(c.deferred) << ")" << std::endl;
      }
   }
   return plan;
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::ir::endQueryChainOwners() {
   chainOwnerStats.flush();
}
// ---------------------------------------------------------------------------------------------------
void IRResolution::noteChainOwner(const WalkedChain& walked, const std::string& who) const {
   if (!verifyEnabled())
      return;
   chainOwnerStats.owners["FactorizedTable" + std::to_string((*prog)[walked.chainTree].legacyRootId) + " root " + std::to_string((*prog)[walked.chainRoot].legacyId)].insert(who);
}
// ---------------------------------------------------------------------------------------------------
const LayoutMap& IRResolution::layout(TreeRef tree) const {
   if (const auto it = layouts.find(tree); it != layouts.end())
      return it->second;
   return layouts.emplace(tree, resolveLayout(*prog, tree, htvMode)).first->second;
}
// ---------------------------------------------------------------------------------------------------
bool IRResolution::chainEntriesKeepOwnCount(IterRef build) const {
   if (!entryCountingBuilds) {
      entryCountingBuilds.emplace();
      for (const IRTree& tree : prog->trees) {
         if (tree.isComposed)
            continue;
         const LayoutMap& own = layout(tree.self);
         for (uint32_t i = 0; i != tree.iterators.size(); ++i) {
            const IterRef iter{tree.self.idx, i};
            for (uint32_t n = 0; n != tree.nodes.size(); ++n) {
               const NodeRef node{tree.self.idx, n};
               const auto it = own.find(node);
               if (it != own.end() && it->second.kind == IRLayout::Kind::ChainList && cachesSubtreeCount(*prog, iter, own, node))
                  entryCountingBuilds->insert((*prog)[chainIndexNode(*prog, own, node)].indexIter);
            }
         }
      }
   }
   return entryCountingBuilds->contains(build);
}
// ---------------------------------------------------------------------------------------------------
const IRCursorPlan& IRResolution::viewCursors(IterRef iter) const {
   if (const auto it = plans.find(iter); it != plans.end())
      return it->second;
   // layout() first, as a separate statement: it may itself insert into `layouts`, and evaluating it inside
   // the emplace argument list would leave the order of the two insertions unspecified.
   const LayoutMap& own = layout(iter.owner());
   IRCursorPlan& resolved = plans.emplace(iter, resolveViewCursors(*prog, iter, own)).first->second;
   // Chain ownership, after the plan: it reads the before-trees' plans, which resolve first (earlier trees only), and
   // the views between an owner and its chain must not hold a second one.
   for (IRCursor& c : resolved.cursors) {
      c.ownedChain = resolveOwnedChain(*this, c);
      if (!c.ownedChain)
         continue;
      c.ownership = Ownership::Owner;
      noteChainOwner(*c.ownedChain, "Persistent iter" + std::to_string((*prog)[c.node].legacyId) + " of FactorizedTable" + std::to_string((*prog)[iter.owner()].legacyRootId) + "::FactorizedIterator" + std::to_string((*prog)[iter].legacyId));
      requireSoleChainOwner(*this, (*prog)[iter.owner()].topIter, c.ownedChain->hops - 1, *c.ownedChain,
                            "Persistent iter" + std::to_string((*prog)[c.node].legacyId) + " of FactorizedTable" + std::to_string((*prog)[iter.owner()].legacyRootId));
   }
   const IRCursorPlan& plan = countDeferred(*prog, resolved);
   // A view cannot wrap a real tree's chain borrow that nothing can construct (ChainRefCtor::None): refused here,
   // where the wrap is resolved, rather than trees later where the view's constructor is emitted.
   for (const IRCursor& c : plan.cursors) {
      if (!c.beforeIter.valid() || !c.beforeNodeInTree.valid() || (*prog)[c.beforeIter.owner()].isComposed)
         continue;
      const IRCursor* before = beforeCursorOf(*this, c);
      if (before == nullptr || before->shape != CursorShape::Ref || !before->anchorChain.valid() || before->chainCtor != ChainRefCtor::None)
         continue;
      const IRProgram& p = *prog;
      throw std::logic_error("view FactorizedTable" + std::to_string(p[iter.owner()].legacyRootId) + " wraps node " + std::to_string(p[before->node].legacyId) +
                             " of FactorizedTable" + std::to_string(p[before->owner.owner()].legacyRootId) + ", borrowed below ChainList " +
                             std::to_string(p[before->anchorChain].legacyId) + " from FactorizedTable" + std::to_string(p[before->delegate.owner()].legacyRootId) +
                             "::FactorizedIterator" + std::to_string(p[before->delegate].legacyId) + ", which nothing can construct from its parent " +
                             std::to_string(p[before->parent].legacyId) + "; not generated yet");
   }
   return plan;
}
// ---------------------------------------------------------------------------------------------------
const IRCursorPlan& IRResolution::realCursors(IterRef iter) const {
   if (const auto it = realPlans.find(iter); it != realPlans.end())
      return it->second;
   const LayoutMap& own = layout(iter.owner()); // separate statement, as in viewCursors
   IRCursorPlan& plan = realPlans.emplace(iter, resolveCursors(*prog, iter, own, htvMode)).first->second;
   // In plan order, so a parent's chainCtor is set before its child's is resolved from it.
   for (IRCursor& c : plan.cursors)
      if (c.anchorChain.valid())
         c.chainCtor = resolveChainRefCtor(*this, c);
   return countDeferred(*prog, plan);
}
// ---------------------------------------------------------------------------------------------------
std::optional<IRCursor> IRResolution::beforeCursorStrict(IterRef beforeIter, NodeRef beforeNode) const {
   if (!(*prog)[beforeIter.owner()].isComposed)
      return std::nullopt;
   const std::vector<IRCursor>& cursors = viewCursors(beforeIter).cursors;

   for (const IRCursor& c : cursors)
      if (c.node == beforeNode)
         return c;
   return std::nullopt;
}
// ---------------------------------------------------------------------------------------------------
