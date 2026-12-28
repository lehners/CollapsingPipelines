#include "factDB/newftree/ir/IRChainRecord.hpp"
#include <stdexcept>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
std::optional<WalkedChain> factDB::ir::chainSteppedBy(const IRResolution& res, IterRef iter, NodeRef node) {
   WalkedChain walked;
   for (int hop = 0; hop != 64; ++hop) {
      const std::optional<IRCursor> cursor = res.beforeCursorStrict(iter, node);
      if (!cursor)
         return std::nullopt;
      if (cursor->shape == CursorShape::Chain) {
         walked.chainTree = cursor->owner.valid() ? cursor->owner.owner() : TreeRef{};
         walked.chainIter = cursor->owner;
         walked.chainRoot = cursor->node;
         return walked;
      }
      if (cursor->shape != CursorShape::Ref || !cursor->wrapsChainRoot || !cursor->isUpperTree)
         return std::nullopt;
      ++walked.hops;
      iter = cursor->beforeIter;
      node = cursor->beforeNodeInTree;
   }
   // Every hop moves to an earlier tree, so this is a depth limit, not a cycle guard. Returning "no chain" would drop
   // the rewind silently, so reaching it fails instead.
   throw std::logic_error("chainSteppedBy: the chain behind node " + std::to_string(res.program()[node].legacyId) +
                          " is more than 64 views up; raise the limit rather than skip the rewind");
}
// ---------------------------------------------------------------------------------------------------
std::optional<WalkedChain> factDB::ir::resolveOwnedChain(const IRResolution& res, const IRCursor& cur) {
   if (cur.shape != CursorShape::Adopted || !cur.isUpperTree)
      return std::nullopt;
   std::optional<WalkedChain> walked = chainSteppedBy(res, cur.beforeIter, cur.beforeNodeInTree);
   if (!walked) {
      // A copy of an upstream Persistent member that itself owns a chain would be a second owner of that chain, and
      // nothing decides which of the two steps it.
      const std::optional<IRCursor> before = res.beforeCursorStrict(cur.beforeIter, cur.beforeNodeInTree);
      if (before && before->ownedChain)
         throw std::logic_error("walkedUpstreamChain: Persistent iter" + std::to_string(res.program()[cur.node].legacyId) + " of FactorizedTable" +
                                std::to_string(res.program()[cur.owner.owner()].legacyRootId) +
                                " copies an upstream Persistent cursor that owns a chain -- two owners of one chain position");
      return std::nullopt;
   }
   ++walked->hops;
   return walked;
}
// ---------------------------------------------------------------------------------------------------
// An append or insert walk visits every alternative of the chain, so it must start at the chain's head. `begin<N>()`
// binds wherever the chain currently is, and a walk without a rewind drops rows silently, so a walk that cannot be
// rewound (no chain cursor, or nested in another walk) fails generation.
WalkedChain factDB::ir::chainToRewind(const IRResolution& res, IterRef iter, NodeRef node, bool readsIterator, const char* walk, TreeRef walkTree) {
   const IRProgram& program = res.program();
   const std::string where = std::string(walk) + " of FactorizedTable" + std::to_string(program[walkTree].legacyRootId) + " over node " +
      std::to_string(program[node].legacyId);
   if (!readsIterator)
      throw std::logic_error("chainToRewind: the chain walk in " + where +
                             " is nested in another chain walk; no rewind is defined for it -- decide it on this query");
   std::optional<WalkedChain> walked = chainSteppedBy(res, iter, node);
   if (!walked)
      throw std::logic_error("chainToRewind: the chain walk in " + where +
                             " reaches no chain cursor to rewind; emitting it without the rewind would drop rows silently");
   return *walked;
}
// ---------------------------------------------------------------------------------------------------
// The chain position `walked` names has one owner at a time: a second one would drain the chain under a Persistent
// cursor, which lives as long as its view iterator. Checks the views on the path to the chain (`start`, `start.upper`,
// ...), not those downstream of the read iterator.
void factDB::ir::requireSoleChainOwner(const IRResolution& res, IterRef start, int views, const WalkedChain& walked, const std::string& who) {
   const IRProgram& program = res.program();
   IterRef it = start;
   for (int i = 0; i != views && it.valid() && program[it.owner()].isComposed; ++i) {
      for (const IRCursor& c : res.viewCursors(it).cursors) {
         if (c.ownedChain && c.ownedChain->chainTree == walked.chainTree && c.ownedChain->chainRoot == walked.chainRoot)
            throw std::logic_error("requireSoleChainOwner: " + who + " steps the chain of FactorizedTable" +
                                   std::to_string(program[walked.chainTree].legacyRootId) + " (root " + std::to_string(program[walked.chainRoot].legacyId) +
                                   ") while Persistent iter" + std::to_string(program[c.node].legacyId) + " of FactorizedTable" +
                                   std::to_string(program[it.owner()].legacyRootId) + " owns it -- two owners of one chain position");
      }
      it = program[it.owner()].topIter;
   }
}
// ---------------------------------------------------------------------------------------------------
