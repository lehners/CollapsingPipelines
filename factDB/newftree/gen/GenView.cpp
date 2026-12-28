#include "factDB/newftree/gen/GenView.hpp"
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/infra/IUSet.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/gen/GenViewCursor.hpp"
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRChainRecord.hpp"
#include "factDB/newftree/ir/IRGraphviz.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRViewQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/newftree/ir/ResolveViewCursors.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <functional>
#include <optional>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// The owner cursor's type: the chain view's own `Iterate<N>` (GenViewCursor.cpp's emitChainRoot).
FWContainer chainOwnerType(const IRProgram& program, const WalkedChain& walked) {
   return fw::fmt("{}::FactorizedIterator{}::Iterate{}", treeName(program[walked.chainTree]), program[walked.chainIter].legacyId, program[walked.chainRoot].legacyId);
}
// ---------------------------------------------------------------------------------------------------
// `using HashtableType = ChainingHashTable<KeyType, ValueType>;` for a chain-backed view's iterator. Written to `out`
// directly: the translator's classname() refers into the translator, which must outlive the use.
void emitChainHashtableType(const IRProgram& program, const IRTree& tree, FileWriter& out) {
   const IRIterator& indexIterator = program[tree.lowerIter];
   const FWContainer qualifiedIteratorName = fw::fmt("{}::{}", treeName(program[tree.lowerTree]), lowerIteratorName(program, tree));
   const FWContainer valueType = sizeSlot(program, tree.lowerIter) ? fw::fmt("std::tuple<size_t, {}>", qualifiedIteratorName) : fw::fmt("{}", qualifiedIteratorName);
   algebra::HashTableTranslator htTranslator("hashtable", algebra::HashTableTranslator::genTypeTuple(hashKeyIUsOrThrow(indexIterator, "GenView")), valueType);
   out << fw::fmt("using HashtableType = {};", htTranslator.classname()) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// The Persistent cursors of this iterator, in preorder: required, not pinned, each an `iter<N>` member.
std::vector<IRCursor> collectPersistent(const IRResolution& res, IterRef iterRef) {
   std::vector<IRCursor> result;
   for (const IRCursor& cursor : res.viewCursors(iterRef).cursors)
      if (cursor.shape == CursorShape::Adopted)
         result.push_back(cursor);
   return result;
}
// ---------------------------------------------------------------------------------------------------
// What Persistent cursor `cursor`'s `{half}.begin{N}(...)` passes, as the before-tree built the node (CtorArg.hpp's
// beginArg); throws where the rule has no answer. Not for a Persistent before-node, which is copied.
BeginArg beginArgOrThrow(const IRProgram& program, const IRCursor& cursor, const IRResolution& res) {
   if (const std::optional<BeginArg> arg = beginArg(res, cursor))
      return *arg;
   throw std::logic_error("GenView: no constructor rule for Persistent cursor " + std::to_string(program[cursor.node].legacyId) +
                          " of FactorizedTable" + std::to_string(program[cursor.owner.owner()].legacyRootId) + " (ir/CtorArg.hpp): " +
                          describeCtorGap(res, cursor));
}
// ---------------------------------------------------------------------------------------------------
// Declares `iter<N>` and `getiter<N>()` for every Persistent cursor, typed as the before-tree's Iterate<M> -- or by
// decltype of its member, where the before-node is Persistent there too and has no struct.
void genViewAdditionalIterators(const IRProgram& program, const IRResolution& res, IterRef iterRef, FileWriter& out) {
   for (const IRCursor& cursor : collectPersistent(res, iterRef)) {
      const IRNode& node = program[cursor.node];
      const IRNode& beforeNode = program[cursor.beforeNode];
      const FWContainer half = program[iterRef.owner()].half(cursor.isUpperTree).member();
      const std::optional<IRCursor> beforeCursor = res.beforeCursorStrict(cursor.beforeIter, cursor.beforeNodeInTree);
      if (const std::optional<WalkedChain>& walked = cursor.ownedChain) {
         out << fw::fmt("{} {};", chainOwnerType(program, *walked), iteratorVar(node)) << fw::endl()
             << fw::fmt("auto {0}() const {{ return {1}; }};", fw::fmt("getiter{}", node.legacyId), iteratorVar(node)) << fw::endl();
      } else if (beforeCursor && beforeCursor->shape == CursorShape::Adopted) {
         out << fw::fmt("decltype({}.{}) {};", half, iteratorVar(beforeNode), iteratorVar(node)) << fw::endl()
             << fw::fmt("auto {0}() const {{ return {1}; }};", fw::fmt("getiter{}", node.legacyId), iteratorVar(node)) << fw::endl();
      } else {
         // over the lower half: built from the hashtable entry's stored (pinned) iterator
         const IterRef viewBuild = program[iterRef.owner()].lowerIter;
         const FWContainer beforeName = cursor.beforeIter == viewBuild ? lowerIteratorName(program, program[iterRef.owner()]) : iteratorName(program[cursor.beforeIter]);
         out << fw::fmt("{}::{}::Iterate{} {};", treeName(program[cursor.beforeIter.owner()]), beforeName, beforeNode.legacyId, iteratorVar(node)) << fw::endl()
             << fw::fmt("auto {0}() const {{ return {1}; }};", fw::fmt("getiter{}", node.legacyId), iteratorVar(node)) << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// Where Persistent cursor `cur` starts under its parent's current position; construction, carry and reset all use it. A
// chain-backed lower half is read through `lowerVar`'s entry (`lower_` in the constructor, `lower` after it), an owned
// upstream chain starts at its head, any other cursor as the before-tree built the node (CtorArg.hpp).
FWContainer persistentStart(const IRProgram& program, const IRResolution& res, const IRTree& tree, const std::unordered_map<NodeRef, const IRCursor*>& byNode,
                            const IRCursor& cur, const char* lowerVar, const IRCursor** readsParent = nullptr) {
   const IRCursor& parentCursor = *byNode.at(cur.parent);
   const bool chainBacked = res.isChainBacked(tree);
   // Under HTV `lower` is an `Entry*`: a lower-side cursor begins through the entry's stored iterator.
   const auto entryValue = [&] { return chainEntryIterator(program, tree.lowerIter, fw::fmt("{}->val", lowerVar)); };
   if (!cur.isUpperTree && parentCursor.node == tree.insertedNode && chainBacked)
      return fw::fmt("{}.begin{}()", entryValue(), program[cur.beforeNode].legacyId);
   if (const std::optional<WalkedChain>& walked = cur.ownedChain)
      return chainOwnerStart(program, "", *walked);
   FWContainer half = cur.isUpperTree ? FWContainer("upper") : chainBacked ? entryValue() :
                                                                             FWContainer("lower");
   // How the before-tree built `beforeNode` decides the call: Persistent there -> a copy of its member; otherwise its
   // constructor's signature (beginArgOrThrow).
   const std::optional<IRCursor> beforeCursor = res.beforeCursorStrict(cur.beforeIter, cur.beforeNodeInTree);
   if (beforeCursor && beforeCursor->shape == CursorShape::Adopted)
      return fw::fmt("{}.{}", std::move(half), iteratorVar(program[cur.beforeNode]));
   switch (beginArgOrThrow(program, cur, res)) {
      case BeginArg::Nothing: return fw::fmt("{}.begin{}()", std::move(half), program[cur.beforeNode].legacyId);
      case BeginArg::ParentMember:
         if (readsParent)
            *readsParent = &parentCursor;
         return fw::fmt("{}.begin{}({})", std::move(half), program[cur.beforeNode].legacyId, iteratorVar(program[parentCursor.node]));
      case BeginArg::ParentFromHalf: {
         // The view's parent is Fixed, at the half's own position: the before-tree's parent cursor is built from the
         // half, outermost ancestor first, as GenViewCursor.cpp builds it for CtorSource::ParentFromHalf. A plain
         // string: fw::fmt would keep references to the loop's locals.
         const std::string entryVal = std::string(lowerVar) + "->val";
         const std::string halfExpr = cur.isUpperTree ? "upper" :
            chainBacked                               ? (sizeSlot(program, tree.lowerIter) ? "std::get<1>(" + entryVal + ")" : "(" + entryVal + ")") :
                                                        "lower"; // the same expression as `half` above (entryValue: chainEntryIterator)
         const std::string scope = "FactorizedTable" + std::to_string(program[cur.beforeIter.owner()].legacyRootId) + "::FactorizedIterator" +
            std::to_string(program[cur.beforeIter].legacyId) + "::Iterate";
         std::string parentArg = halfExpr;
         for (NodeRef p : beforeParentChain(res, *beforeCursorOf(res, cur)))
            parentArg = scope + std::to_string(program[p].legacyId) + "(" + parentArg + ")";
         return fw::fmt("{}.begin{}({})", halfExpr, program[cur.beforeNode].legacyId, std::move(parentArg));
      }
   }
   throw std::logic_error("GenView: unknown BeginArg");
}
// ---------------------------------------------------------------------------------------------------
// The view iterator's constructor: upper/lower (under HTV the hashtable and the chain head) plus one init entry per
// Persistent cursor, by member name (members initialize in declaration order). Each `begin<M>()` takes the parent's
// member or nothing, as the before-tree built the node (beginArgOrThrow).
void genViewConstructor(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRIterator& iter = program[iterRef];
   const IRCursorPlan plan = res.viewCursors(iterRef);
   std::unordered_map<NodeRef, const IRCursor*> byNode;
   for (const IRCursor& cursor : plan.cursors)
      byNode.emplace(cursor.node, &cursor);

   // HTV: the hashtable and the looked-up chain head are parameters; the lookup is the pipeline's.
   if (res.isChainBacked(tree)) {
      out << fw::fmt("FactorizedIterator{}({}::FactorizedIterator{}& upper_, HashtableType& ht_, HashtableType::Entry* lower_)",
                     iter.legacyId, treeName(program[tree.topTree]), program[tree.topIter].legacyId)
          << fw::endl()
          << " : upper(upper_), ht(ht_), lower(lower_), lowerBegin(lower_)";
   } else {
      // after a TopInsert, `lower_` is the probe's hashtable entry value: the lower iterator's stored (pinned) instance
      out << fw::fmt("FactorizedIterator{}({}::FactorizedIterator{}& upper_, const {}::{}& lower_)",
                     iter.legacyId, treeName(program[tree.topTree]), program[tree.topIter].legacyId, treeName(program[tree.lowerTree]), lowerIteratorName(program, tree))
          << fw::endl()
          << " : upper(upper_), lower(lower_)";
   }
   // Each Persistent cursor starts where persistentStart says. A start read from a stepping parent digit is taken only
   // where that parent stands on an element, since the list it starts on can be empty. Otherwise the digit starts at
   // its end, and operator++ re-begins it from a valid parent.
   for (const IRCursor& cursor : plan.cursors) {
      if (cursor.shape != CursorShape::Adopted)
         continue;
      const FWContainer var = iteratorVar(program[cursor.node]);
      const IRCursor* parent = nullptr;
      FWContainer start = persistentStart(program, res, tree, byNode, cursor, "lower_", &parent);
      if (parent != nullptr && cursorSteps(res, *parent))
         out << fw::fmt(", {0}({1}.isLast() ? atEnd<decltype({0})>() : {2})", var, iteratorVar(program[parent->node]), std::move(start));
      else
         out << fw::fmt(", {}({})", var, std::move(start));
   }
   // A digit can start on an empty list, which is no tuple, so step until the position is valid. Only where
   // genViewIncrement emits an operator++: a view with neither a Persistent digit nor its own chain has nothing
   // that can stand past its list.
   if (res.isChainBacked(tree) || !collectPersistent(res, iterRef).empty())
      out << " { while (!isLast() && isAnyLast()) ++*this; }" << fw::endl();
   else
      out << " {}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Resets Persistent cursor `cur` to its first position under its parent's current one.
void emitViewCursorReset(const IRProgram& program, const IRResolution& res, const IRTree& tree, const std::unordered_map<NodeRef, const IRCursor*>& byNode,
                         const IRCursor& cur, FileWriter& out) {
   out << fw::fmt("{} = {};", iteratorVar(program[cur.node]), persistentStart(program, res, tree, byNode, cur, "lower")) << fw::endl();
}
void emitViewIncrementLevel(const IRProgram& program, const IRResolution& res, const IRTree& tree,
                            const std::unordered_map<NodeRef, const IRCursor*>& byNode,
                            const std::vector<IRCursor>& reversed, size_t idx, HTVMode mode, FileWriter& out) {
   const IRCursor& cur = reversed[idx];
   const FWContainer var = iteratorVar(program[cur.node]);
   const bool isOutermost = idx + 1 >= reversed.size();
   // The view's case-1 chain root parenting the outermost cursor is a carry too: step the chain, then restart `cur`
   // over the new entry. Only in a chain-backed view.
   const bool chainRootOuter = isOutermost && cur.parent == tree.insertedNode && res.isChainBacked(tree);
   // A case-1 chain root (required by this iterator) whose outermost Persistent cursor is *not* below it --
   // e.g. a cursor over the upper half -- still has to be stepped: it is then the outermost digit itself.
   const bool chainCarryOuter = isOutermost && !chainRootOuter && res.isChainBacked(tree) &&
      isNodeRequired(program, cur.owner, tree.insertedNode);
   // Only a stepping cursor is a digit (cursorSteps). A Persistent member over a real FixedCursor has one value per
   // position: its level is just its carry.
   const bool steps = cursorSteps(res, cur);
   if (!steps && isOutermost && !chainRootOuter && !chainCarryOuter)
      throw std::logic_error("emitViewIncrementLevel: Persistent iter" + std::to_string(program[cur.node].legacyId) +
                             " of FactorizedTable" + std::to_string(tree.legacyRootId) +
                             " does not step and is the outermost digit with no chain to carry into -- nothing ends the iteration");
   if (steps)
      out << fw::fmt("if (!{0}.isLast()) ++{0};", var) << fw::endl()
          << fw::fmt("while ({0}.isLast()) {{", var) << fw::endl();
   if (chainRootOuter) {
      // The case-1 chain step, guarded (a reset can land on an empty entry), then `var` restarted over the new entry.
      out << "if (lower != nullptr) lower = ht.lookupNext(lower);" << fw::endl()
          << "while (lower == nullptr) {" << fw::endl()
          << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl()
          << "}" << fw::endl();
      emitViewCursorReset(program, res, tree, byNode, cur, out);
   } else if (chainCarryOuter) {
      // The chain is the outermost digit: step it, stop when exhausted, else restart `cur`. When `cur` is the upper
      // view's chain cursor, restarting rewinds that chain to its head.
      out << "if (lower != nullptr) lower = ht.lookupNext(lower);" << fw::endl()
          << "while (lower == nullptr) {" << fw::endl()
          << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl()
          << "}" << fw::endl();
      emitViewCursorReset(program, res, tree, byNode, cur, out);
   } else if (isOutermost) {
      out << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl();
   } else {
      emitViewIncrementLevel(program, res, tree, byNode, reversed, idx + 1, mode, out);
      emitViewCursorReset(program, res, tree, byNode, cur, out);
   }
   if (steps)
      out << "}" << fw::endl()
          << fw::fmt("assert(!{}.isLast());", var) << fw::endl();
}
// `operator++`: an odometer over the Persistent cursors, the last in preorder the fastest digit; each level's carry
// nests the next outer one (emitViewIncrementLevel). The view's own chain, where this iterator walks it, is the
// outermost digit.
void genViewIncrement(const IRProgram& program, const IRResolution& res, IterRef iterRef, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[iterRef.owner()];
   const IRCursorPlan& plan = res.viewCursors(iterRef);
   std::unordered_map<NodeRef, const IRCursor*> byNode;
   for (const IRCursor& cursor : plan.cursors)
      byNode.emplace(cursor.node, &cursor);
   std::vector<IRCursor> persistent = collectPersistent(res, iterRef);
   const IRIterator& iter = program[iterRef];
   const auto emitOdometer = [&] {
      std::reverse(persistent.begin(), persistent.end()); // innermost (deepest preorder) first
      out << fw::fmt("FactorizedIterator{}& operator++() {{", iter.legacyId) << fw::endl();
      emitViewIncrementLevel(program, res, tree, byNode, persistent, 0, mode, out);
      out << "return *this;" << fw::endl()
          << "}" << fw::endl();
   };

   if (res.isChainBacked(tree)) {
      // Case 1: the chain root is required, so this operator++ steps `lower` through every alternative, the Persistent
      // cursors below it interleaved. Case 2: the chain belongs to its ChainRoot cursor and is not stepped here, but
      // the Persistent cursors still are, since isLast() waits on them.
      if (!persistent.empty()) {
         emitOdometer();
         return;
      }
      if (!isNodeRequired(program, iterRef, tree.insertedNode)) {
         // Closes the single row with `done`, leaving `lower` (the chain position) alone -- see usesDoneSentinel.
         out << fw::fmt("FactorizedIterator{}& operator++() {{", iter.legacyId) << fw::endl()
             << "done = true;" << fw::endl()
             << "return *this;" << fw::endl()
             << "}" << fw::endl();
         return;
      }
      out << fw::fmt("FactorizedIterator{}& operator++() {{", iter.legacyId) << fw::endl()
          << "lower = ht.lookupNext(lower);" << fw::endl()
          << "return *this;" << fw::endl()
          << "}" << fw::endl();
      return;
   }
   if (!persistent.empty())
      emitOdometer(); // otherwise nothing to increment, isLast() already covers it
}
// ---------------------------------------------------------------------------------------------------
// isLast()'s conjunction: `iter<N>.isLast()` for every required, unpinned node with a stepping cursor. The chain
// root's conjunct is seeded by genViewIsLast: a case-1 chain root has no `iter<N>`.
void emitViewIsLastBody(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, NodeRef ref, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];
   if (ref == tree.insertedNode && res.isChainBacked(tree)) {
      // covered by genViewIsLast's seed; nothing to add here.
   } else if (!layout.at(ref).pinned && !isNonSteppingPersistent(res, iterRef, ref)) {
      // A non-stepping Persistent member has no isLast(); the digit it is carried into decides.
      out << fw::separator() << iteratorVar(node) << ".isLast()";
   }
   for (NodeRef child : node.children)
      if (isNodeRequired(program, iterRef, child))
         emitViewIsLastBody(program, res, treeRef, iterRef, layout, child, mode, out);
}
// `isLast()`: under HTV `upper.isLast() || (...)`. The chain root contributes `lower == nullptr` in case 1
// and the one-row sentinel `done` in case 2 without Persistent cursors (usesDoneSentinel), nothing in case 2 with them:
// the odometer decides, and an empty run would yield one spurious row.
void genViewIsLast(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   if (res.isChainBacked(tree)) {
      const bool chainRootRequired = isNodeRequired(program, iterRef, tree.insertedNode);
      const bool havePersistent = !collectPersistent(res, iterRef).empty();
      const bool seedChainSentinel = chainRootRequired || !havePersistent;
      // Without a sentinel seed, only the Persistent digits' own `isLast()` ends the iteration. If none of them
      // steps, none contributes a conjunct (emitViewIsLastBody), and `isLast()` would be constantly true.
      if (!seedChainSentinel && !usesDoneSentinel(res, tree, iterRef)) {
         bool anySteps = false;
         for (const IRCursor& cursor : collectPersistent(res, iterRef))
            anySteps |= cursorSteps(res, cursor);
         if (!anySteps)
            throw std::logic_error("genViewIsLast: FactorizedTable" + std::to_string(tree.legacyRootId) +
                                   "'s iterator has only non-stepping Persistent cursors and no chain sentinel -- nothing ends it");
      }
      const char* seed = usesDoneSentinel(res, tree, iterRef) ? "bool isLast() const { return upper.isLast() || (done" : seedChainSentinel ? "bool isLast() const { return upper.isLast() || (lower == nullptr" :
                                                                                                                                             "bool isLast() const { return upper.isLast() || (true";
      out << seed
          << fw::pushSeparator(" && ", false, false);
      emitViewIsLastBody(program, res, treeRef, iterRef, layout, tree.root, mode, out);
      out << "); }" << fw::endl() << fw::popSeparator();
   } else {
      out << "bool isLast() const { return true" << fw::pushSeparator(" && ", false, false);
      emitViewIsLastBody(program, res, treeRef, iterRef, layout, tree.root, mode, out);
      out << "; }" << fw::endl() << fw::popSeparator();
   }
   // `isAnyLast()`: some digit stands past its list, so the current position is no tuple -- the constructor settles on
   // the first one that is (genViewConstructor), as a real tree's iterator does after begin (GenIterator.cpp).
   out << "bool isAnyLast() const { return false" << fw::pushSeparator(" || ", false, false);
   emitViewIsLastBody(program, res, treeRef, iterRef, layout, tree.root, mode, out);
   out << "; }" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
// `getiter<N>Ref()` of a view iterator, the cursor a cache compares: the chain position `lower`, a
// Persistent cursor's `iter<N>.refCursor()`, or for a pinned node the half's accessors of its collected nodes.
void emitViewGetIteratorRefBody(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, NodeRef ref, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];
   const bool required = isNodeRequired(program, iterRef, ref);
   const bool available = layout.at(ref).pinned;
   if (ref == tree.insertedNode && res.isChainBacked(tree)) {
      // The chain position: `lower` itself, the raw `Entry*`, is the cursor a cache compares.
      declcheck::declare(declcheck::Member::GetIterRef, tree.legacyRootId, program[iterRef].legacyId, node.legacyId);
      out << fw::fmt("auto get{}Ref() const {{ return lower; }}", iteratorVar(node)) << fw::endl();
   } else if (required && !available) {
      declcheck::declare(declcheck::Member::GetIterRef, tree.legacyRootId, program[iterRef].legacyId, node.legacyId);
      out << fw::fmt("auto get{0}Ref() const {{ return {0}.refCursor(); }}", iteratorVar(node)) << fw::endl();
   } else if (available && node.kind != IRNode::Kind::Owning) {
      const auto& collected = node.collectedNodes;
      // The half by the node's own pivot (halfOf); owningHalf on a collected node can name the wrong one.
      const Half nodeHalf = program.halfOf(tree.self, ref);
      const FWContainer half = nodeHalf.member();
      // Forward to each collected node's counterpart in the half, only where the half declares its accessor (a node
      // inside a chain has none); otherwise nothing is emitted.
      const TreeRef halfTree = nodeHalf.tree;
      const IterRef halfIter = nodeHalf.iter;
      std::vector<uint32_t> forwardIds;
      bool forwardable = true;
      for (NodeRef c : collected) {
         const NodeRef inHalf = program.translate(c, halfTree);
         const NodeRef named = inHalf.valid() ? inHalf : c;
         if (!declaresGetIterRef(res, halfTree, halfIter, named)) {
            forwardable = false;
            break;
         }
         forwardIds.push_back(program[named].legacyId);
      }
      if (!forwardable) {
         for (NodeRef child : node.children)
            emitViewGetIteratorRefBody(program, res, treeRef, iterRef, layout, child, mode, out);
         return;
      }
      declcheck::declare(declcheck::Member::GetIterRef, tree.legacyRootId, program[iterRef].legacyId, node.legacyId);
      for (uint32_t id : forwardIds)
         declcheck::use(declcheck::Member::GetIterRef, program[halfTree].legacyRootId, program[halfIter].legacyId, id, "GenView.cpp's getiter<N>Ref forward");
      auto listIterator = fw::iter(forwardIds | std::views::transform([&](uint32_t id) { return fw::fmt("{}.getiter{}Ref()", half, id); }));
      if (collected.size() == 1)
         out << fw::fmt("auto get{}Ref() const {{ return {}; }}", iteratorVar(node), listIterator) << fw::endl();
      else
         out << fw::fmt("auto get{}Ref() const {{ return std::make_tuple({}); }}", iteratorVar(node), listIterator) << fw::endl();
   }
   for (NodeRef child : node.children)
      emitViewGetIteratorRefBody(program, res, treeRef, iterRef, layout, child, mode, out);
}
void genViewGetIteratorRef(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   emitViewGetIteratorRefBody(program, res, treeRef, iterRef, layout, tree.root, mode, out);
}
// ---------------------------------------------------------------------------------------------------
// All IUs anywhere in `treeRef`'s own structure, from the lowered IR rather than the FTree it was lowered from.
IUSet collectTreeIUs(const IRProgram& program, TreeRef treeRef) {
   IUSet result;
   for (const IRNode& node : program[treeRef].nodes)
      for (const IU* iu : node.ius)
         result.insert(iu);
   return result;
}
// The IUs of every node of `tree` pinned by the merge inputs' iterators, except a wrap of another view's chain root
// (IRLayout::wrapsChainRoot): its whole wrapped chain is not one row.
IUSet collectAvailableIUs(const IRProgram& program, const IRTree& tree, const LayoutMap& layout) {
   IUSet result;
   for (NodeRef ref : tree.preorder)
      if (layout.at(ref).pinned && !layout.at(ref).wrapsChainRoot)
         for (const IU* iu : program[ref].ius)
            result.insert(iu);
   return result;
}
// ---------------------------------------------------------------------------------------------------
// The real tree and iterator `node` belongs to, through any number of view levels (always translating the original
// node).
struct RealHalf {
   TreeRef tree;
   IterRef iter; ///< meaningless (and unused) until `tree` is genuinely real -- see resolveRealHalf's own recursion.
};
RealHalf resolveRealHalf(const IRProgram& program, TreeRef currentTree, IterRef currentIter, NodeRef node) {
   const IRTree& tree = program[currentTree];
   if (!tree.isComposed)
      return {currentTree, currentIter};
   const Half half = program.halfOf(currentTree, node);
   return resolveRealHalf(program, half.tree, half.iter, node);
}
// ---------------------------------------------------------------------------------------------------
// The flat tuples of the whole list `list` of `ref`, a node below a chain entry, read through the entry's build-side
// iterator `build` with nothing fixed. The list holds the build side's rows, so a child's slot is the build-side
// node's. Names are passed as copies: fw::fmt keeps references to lvalue arguments.
FWContainer entryWholeListTuples(const IRProgram& program, const IRResolution& res, IterRef build, const LayoutMap& beforeLayout, NodeRef ref, FWContainer list) {
   const IRNode& node = program[ref];
   const std::string id = std::to_string(node.legacyId);
   if (beforeLayout.at(ref).kind == IRLayout::Kind::ChainList) {
      if (chainSumCached(program, res, beforeLayout, ref))
         return cachedChainListTuples(program, chainBuild(program, beforeLayout, ref), std::move(list), node.legacyId);
      return fw::fmt("[&] {{ size_t n = 0; for (const auto& {0} : {1}) n += {2}; return n; }}()", "wholeEntry" + id, std::move(list),
                     chainEntryTuples(program, chainBuild(program, beforeLayout, ref), fw::fmt("{}", "wholeEntry" + id)));
   }
   if (node.isLeaf())
      return fw::fmt("{}.size()", std::move(list));
   const NodeRef inBuild = program.translate(ref, build.owner());
   const auto& kids = program[inBuild].children;
   FWContainer product = fw::fmt("1");
   for (NodeRef child : node.children) {
      const auto idx = static_cast<size_t>(std::find(kids.begin(), kids.end(), program.translate(child, build.owner())) - kids.begin());
      product = fw::fmt("{} * {}", std::move(product),
                        entryWholeListTuples(program, res, build, beforeLayout, child, fw::fmt("std::get<{}>({})", resolveSlots(program[inBuild]).children.at(idx), "wholeElement" + id)));
   }
   return fw::fmt("[&] {{ size_t n = 0; for (const auto& {0} : {1}) n += {2}; return n; }}()", "wholeElement" + id, std::move(list), std::move(product));
}
// ---------------------------------------------------------------------------------------------------
// One before-tree node's contribution to a view's iteratedTupleSize half, counted through the before-tree's own
// iterator (`beforeIter`). A node that iterator fixes, or a Persistent cursor of the view (`persistentRealRefs`), adds
// no factor and is read at its position from the instance `realIter` names.
void emitViewIteratedTupleSizeBody(const IRProgram& program, const IRResolution& res, IterRef beforeIter, const LayoutMap& beforeLayout, NodeRef ref,
                                   const std::unordered_map<NodeRef, FWContainer>& persistentRealRefs, const std::optional<std::string>& realIter,
                                   const FWContainer& currentElement, const FWContainer& sizeVar, FileWriter& out) {
   const IRNode& node = program[ref];
   const auto persistentIt = persistentRealRefs.find(ref);
   // LAZY: a ChainList of the before-tree, counted as the real tree counts it: unfixed, the sum of its entries' counts;
   // fixed at one entry, that entry's count, with every node below it fixed separately divided out as a whole list (an
   // inner ChainList's entry count multiplied back in).
   if (beforeLayout.at(ref).kind == IRLayout::Kind::ChainList) {
      const auto refuse = [&](NodeRef chain, const std::string& why) {
         throw std::logic_error("view iteratedTupleSize: ChainList " + std::to_string(program[chain].legacyId) + " of the before-tree " + why +
                                "; not generated yet");
      };
      // Emits `size_t fixed<chain> = ...;`, the tuples below `chain` fixed at entry `entry` -- as statements, since
      // fw::fmt keeps references to lvalue arguments; `entry` builds the expression afresh.
      const auto emitFixedEntryCount = [&](const auto& self, NodeRef chain, const std::function<FWContainer()>& entry) -> void {
         const IRNode& chainNode = program[chain];
         const uint32_t id = chainNode.legacyId;
         if (chainNode.isLeaf()) {
            out << fw::fmt("size_t fixed{} = 1;", id) << fw::endl();
            return;
         }
         const IterRef build = program[chainIndexNode(program, beforeLayout, chain)].indexIter;
         out << fw::fmt("const auto& entryIter{} = {};", id, chainEntryIterator(program, build, entry())) << fw::endl()
             << fw::fmt("size_t fixed{} = {};", id, chainEntryTuples(program, build, entry())) << fw::endl();
         std::vector<NodeRef> below(chainNode.children.begin(), chainNode.children.end());
         while (!below.empty()) {
            const NodeRef d = below.back();
            below.pop_back();
            // A node the entry's build-side iterator fixes is one position per entry (fixedByBuild), already inside the
            // entry's count however `beforeIter` positions it: walked through, never divided out. Its accessor on the
            // entry's iterator yields that position's row, not a list.
            if (fixedByBuild(program, build, program.translate(d, build.owner()))) {
               below.insert(below.end(), program[d].children.begin(), program[d].children.end());
               continue;
            }
            // Fixed separately: by a Persistent cursor or a position of `beforeIter`'s own. A node the entry pins is
            // inside the entry's count and walked through.
            const auto fixed = persistentRealRefs.find(d);
            const bool ownPosition = fixed == persistentRealRefs.end() && hasOwnPosition(program, beforeIter, beforeLayout, d);
            if (fixed == persistentRealRefs.end() && !ownPosition) {
               below.insert(below.end(), program[d].children.begin(), program[d].children.end());
               continue;
            }
            const NodeRef inBuild = program.translate(d, build.owner());
            if (!inBuild.valid())
               refuse(chain, "has a node fixed separately that its build side does not hold (" + std::to_string(program[d].legacyId) + ")");
            // The entry's iterator reads the node's list in its parent's element, so it must sit at one position of every
            // node between the chain and the node.
            for (NodeRef up = program[d].parent; up != chain; up = program[up].parent)
               if (!fixedByBuild(program, build, program.translate(up, build.owner())))
                  refuse(chain, "has a node fixed separately below a node its entry does not fix (" + std::to_string(program[d].legacyId) + " below " + std::to_string(program[up].legacyId) + ")");
            const uint32_t childId = program[d].legacyId;
            out << fw::fmt("const auto& list{} = entryIter{}.template get<{}>();", childId, id, pbEnumValue(program[build.owner()], *program[inBuild].ius.front()))
                << fw::endl();
            if (beforeLayout.at(d).kind == IRLayout::Kind::ChainList) {
               if (chainSumCached(program, res, beforeLayout, d))
                  out << fw::fmt("size_t listTuples{} = {};", childId, cachedChainListTuples(program, chainBuild(program, beforeLayout, d), fw::fmt("list{}", childId), childId)) << fw::endl();
               else
                  out << fw::fmt("size_t listTuples{} = 0;", childId) << fw::endl()
                      << fw::fmt("for (const auto& chainEntry{0} : list{0}) listTuples{0} += {1};", childId,
                                 chainEntryTuples(program, chainBuild(program, beforeLayout, d), fw::fmt("chainEntry{}", childId)))
                      << fw::endl();
               // The child's own entry: the Persistent cursor's, or the one `beforeIter`'s instance sits at. Only an inner
               // ChainList with children reads it; a leaf contributes a factor of 1.
               if (ownPosition && !program[d].isLeaf() && !realIter)
                  refuse(chain, "has a node below it fixed by an iterator instance this view cannot name (" + std::to_string(childId) + ")");
               if (ownPosition)
                  declcheck::use(declcheck::Member::GetIterRef, program[beforeIter.owner()].legacyRootId, program[beforeIter].legacyId, childId,
                                 "GenView.cpp's view size walk");
               self(self, d, [&] {
                  return ownPosition ? fw::fmt("*{}.getiter{}Ref()", *realIter, childId) : fw::fmt("{}.element()", fixed->second);
               });
               out << fw::fmt("fixed{0} = fixed{0} / listTuples{1} * fixed{1};", id, childId) << fw::endl();
            } else if (program[d].isLeaf()) {
               out << fw::fmt("fixed{0} /= list{1}.size();", id, childId) << fw::endl();
            } else {
               // A plain node with children, fixed at one element: its whole list is divided out and the tuples below
               // that element multiplied back in, counted as the view counts a fixed node (each node below it fixed
               // again at its own position) -- GenIterator.cpp's fixedPlainTuples for a real tree.
               if (ownPosition && !realIter)
                  refuse(chain, "has a node below it fixed by an iterator instance this view cannot name (" + std::to_string(childId) + ")");
               out << fw::fmt("size_t listTuples{} = {};", childId, entryWholeListTuples(program, res, build, beforeLayout, d, fw::fmt("list{}", childId))) << fw::endl()
                   << fw::fmt("size_t fixed{} = 1;", childId) << fw::endl();
               emitViewIteratedTupleSizeBody(program, res, beforeIter, beforeLayout, d, persistentRealRefs, realIter, fw::fmt("list{}", childId), fw::fmt("fixed{}", childId), out);
               out << fw::fmt("fixed{0} = fixed{0} / listTuples{1} * fixed{1};", id, childId) << fw::endl();
            }
         }
      };
      if (node.isLeaf() && (persistentIt != persistentRealRefs.end() || isNodeRequired(program, beforeIter, ref))) {
         // fixed at one entry, nothing below it: a factor of 1
      } else if (persistentIt != persistentRealRefs.end()) {
         out << "{" << fw::endl();
         emitFixedEntryCount(emitFixedEntryCount, ref, [&] { return fw::fmt("{}.element()", persistentIt->second); });
         out << fw::fmt("{} *= fixed{};", sizeVar, node.legacyId) << fw::endl() << "}" << fw::endl();
      } else if (isNodeRequired(program, beforeIter, ref)) {
         if (!realIter)
            refuse(ref, "is fixed by an iterator instance this view cannot name");
         out << "{" << fw::endl();
         declcheck::use(declcheck::Member::GetIterRef, program[beforeIter.owner()].legacyRootId, program[beforeIter].legacyId, node.legacyId,
                        "GenView.cpp's view size walk");
         emitFixedEntryCount(emitFixedEntryCount, ref, [&] { return fw::fmt("*{}.getiter{}Ref()", *realIter, node.legacyId); });
         out << fw::fmt("{} *= fixed{};", sizeVar, node.legacyId) << fw::endl() << "}" << fw::endl();
      } else {
         for (const auto& [fixedNode, var] : persistentRealRefs)
            for (NodeRef up = program[fixedNode].parent; up.valid(); up = program[up].parent)
               if (up == ref)
                  refuse(ref, "is not fixed, but a node below it is (" + std::to_string(program[fixedNode].legacyId) + ")");
         if (chainSumCached(program, res, beforeLayout, ref))
            out << fw::fmt("{} *= {};", sizeVar, cachedChainListTuples(program, chainBuild(program, beforeLayout, ref), fw::fmt("{}", currentElement), node.legacyId)) << fw::endl();
         else
            emitChainListTupleCount(program, chainBuild(program, beforeLayout, ref), currentElement, sizeVar, node.legacyId, out);
      }
      return;
   }
   if (persistentIt != persistentRealRefs.end()) {
      // A Persistent cursor fixes `ref`: everything below reads its `.element()`, not the parent's list.
      const FWContainer element = fw::fmt("{}.element()", persistentIt->second);
      for (NodeRef child : node.children) {
         const FWContainer childElement = fw::fmt("std::get<{}>({})", childSlot(program, beforeLayout, ref, child), element);
         emitViewIteratedTupleSizeBody(program, res, beforeIter, beforeLayout, child, persistentRealRefs, realIter, childElement, sizeVar, out);
      }
   } else if (isNodeRequired(program, beforeIter, ref)) {
      if (realIter && !node.children.empty())
         declcheck::use(declcheck::Member::GetIterRef, program[beforeIter.owner()].legacyRootId, program[beforeIter].legacyId, node.legacyId,
                        "GenView.cpp's view size walk");
      const FWContainer element = realIter ? fw::fmt("*{}.getiter{}Ref()", *realIter, node.legacyId) : fw::fmt("{}", currentElement);
      for (NodeRef child : node.children) {
         const FWContainer childElement = fw::fmt("std::get<{}>({})", childSlot(program, beforeLayout, ref, child), element);
         emitViewIteratedTupleSizeBody(program, res, beforeIter, beforeLayout, child, persistentRealRefs, realIter, childElement, sizeVar, out);
      }
   } else if (node.isLeaf()) {
      out << fw::fmt("{} *= {}.size();", sizeVar, currentElement) << fw::endl();
   } else {
      const FWContainer loopVar = fw::fmt("iterSize{}", node.legacyId);
      const FWContainer sumVar = fw::fmt("sum{}", node.legacyId);
      const FWContainer localSizeVar = fw::fmt("size{}", node.legacyId);
      out << fw::fmt("size_t {} = 0;", sumVar) << fw::endl()
          << fw::fmt("for (auto& {} : {}) {{", loopVar, currentElement) << fw::endl()
          << fw::fmt("  size_t {} = 1;", localSizeVar) << fw::endl();
      for (NodeRef child : node.children) {
         const FWContainer childElement = fw::fmt("std::get<{}>({})", childSlot(program, beforeLayout, ref, child), loopVar);
         emitViewIteratedTupleSizeBody(program, res, beforeIter, beforeLayout, child, persistentRealRefs, realIter, childElement, localSizeVar, out);
      }
      out << fw::fmt("  {} += {};", sumVar, localSizeVar) << fw::endl()
          << "}" << fw::endl()
          << fw::fmt("{} *= {};", sizeVar, sumVar) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
// The instance of `real.iter` the outermost Persistent cursor `cursor` sits in, as an expression: `(*iter<N>.iter)` when
// the before-tree is the real tree and built a FixedCursor, `iter<N>.refCursor()` when it is a view whose chain stores
// the real tree's iterators. nullopt otherwise.
std::optional<std::string> realIteratorOf(const IRProgram& program, const IRResolution& res, const IRCursor& cursor, const RealHalf& real) {
   const TreeRef beforeTree = cursor.beforeIter.owner();
   const std::string var = "iter" + std::to_string(program[cursor.node].legacyId);
   const auto shapeThere = [&](const IRCursorPlan& plan) -> std::optional<CursorShape> {
      for (const IRCursor& c : plan.cursors)
         if (c.node == cursor.beforeNodeInTree)
            return c.shape;
      return std::nullopt;
   };
   if (beforeTree == real.tree && cursor.beforeIter == real.iter) {
      if (shapeThere(res.realCursors(cursor.beforeIter)) == CursorShape::Fixed)
         return "(*" + var + ".iter)";
   } else if (program[beforeTree].isComposed && program[beforeTree].lowerTree == real.tree && program[beforeTree].lowerIter == real.iter) {
      if (shapeThere(res.viewCursors(cursor.beforeIter)) == CursorShape::Chain)
         return var + ".refCursor()";
   }
   return std::nullopt;
}
// ---------------------------------------------------------------------------------------------------
// What every step of a view iterator's iteratedTupleSize reads: the view, its iterator and plan, and the Persistent
// cursors whose own parent is not Persistent (`outermost`).
struct ViewCount {
   const IRProgram& program;
   const IRResolution& res;
   const IRTree& tree;
   IterRef iterRef;
   const IRIterator& iter;
   const LayoutMap& layout;
   const IRCursorPlan& plan;
   const std::unordered_map<NodeRef, const IRCursor*>& byNode;
   const std::vector<IRCursor>& outermost;
   FileWriter& out;
};
// The lower half of a chain-backed view, counted from its chain entries; false where the Persistent walk counts it
// instead (case 1 with a nested Persistent cursor).
bool emitChainEntryCount(const ViewCount& vc) {
   const IRProgram& program = vc.program;
   const IRTree& tree = vc.tree;
   const IterRef iterRef = vc.iterRef;
   const IRCursorPlan& plan = vc.plan;
   FileWriter& out = vc.out;

   // HTV: `lower` is an `Entry*`; each chain entry's iterator is a complete lower-tree position. Case 2 (root not
   // required): the whole chain is this one row, so sum every entry. Case 1: this iterator walks the chain, so only the
   // current entry counts.
   if (isNodeRequired(program, iterRef, tree.insertedNode)) {
      // ...unless a Persistent cursor steps inside the entry: then each row is one of its positions, which the generic
      // walk below counts.
      bool haveNestedPersistent = false;
      for (const IRCursor& cursor : plan.cursors)
         if (cursor.shape == CursorShape::Adopted && !cursor.isUpperTree)
            haveNestedPersistent = true;
      if (!haveNestedPersistent) {
         const FWContainer entryValue = chainEntryIterator(program, tree.lowerIter, FWContainer("lower->val"));
         out << fw::fmt("size_t iteratedTupleSize_lower(bool useCache) const {{ return {}.iteratedTupleSize(useCache); }}", entryValue) << fw::endl();
         return true;
      }
   } else {
      const FWContainer entryValue = chainEntryIterator(program, tree.lowerIter, FWContainer("e->val"));
      // No memo of this sum per chain head: every entry's count is already cached, so on short chains a memo costs more
      // than it saves.
      out << "size_t iteratedTupleSize_lower(bool useCache) const {" << fw::endl()
          << "size_t size = 0;" << fw::endl()
          << "for (auto* e = lower; e != nullptr; e = ht.lookupNext(e))" << fw::endl()
          << fw::fmt("  size += {}.iteratedTupleSize(useCache);", entryValue) << fw::endl()
          << "return size;" << fw::endl()
          << "}" << fw::endl();
      return true;
   }
   return false;
}
// The upper half is all of `upper`'s tree and requires nothing `upper`'s iterator does not: each row is one `upper`
// position, counted by `upper` itself. Not when the half is only part of that tree.
bool isFixedByWholeUpper(const ViewCount& vc) {
   const IRProgram& program = vc.program;
   const IRTree& tree = vc.tree;
   size_t inUpper = 0;
   for (NodeRef n : tree.preorder) {
      const NodeRef there = program.translate(n, tree.topTree);
      if (!there.valid())
         continue;
      ++inUpper;
      if (isNodeRequired(program, vc.iterRef, n) && !isNodeRequired(program, tree.topIter, there))
         return false;
   }
   return inUpper == program[tree.topTree].preorder.size();
}
// A required case-1 chain wrap (ForwardWhole, no cursor): the outer walk visits its whole originating chain one row at
// a time, so it counts as 1. Walk the merge chain only to the tree where the node becomes the Index node, multiplying
// in each hop's other side; drilling to the base table overcounts. False where it does not apply.
bool emitChainWrapCount(const ViewCount& vc, bool isUpper) {
   const IRProgram& program = vc.program;
   const IRResolution& res = vc.res;
   const IRTree& tree = vc.tree;
   const IterRef iterRef = vc.iterRef;
   const IRIterator& iter = vc.iter;
   FileWriter& out = vc.out;
   const char* half = tree.half(isUpper).member();

   std::vector<NodeRef> forwardWholeRequired;
   for (NodeRef n : tree.preorder) {
      const bool nIsUpper = program.halfOf(tree.self, n).upper;
      const bool ownsIteratedIU = std::ranges::any_of(program[n].ius, [&](const IU* iu) { return iter.iteratedIUs.contains(iu); });
      if (nIsUpper == isUpper && ownsIteratedIU && isForwardWhole(res, iterRef, n))
         forwardWholeRequired.push_back(n);
   }
   if (forwardWholeRequired.size() == 1) {
      // Plain strings: a fw::fmt chain built in a loop would reference the value it overwrites.
      const std::string cacheArg = isUpper ? "0" : "useCache";
      std::vector<std::string> factors;
      std::string path = tree.half(isUpper).member();
      TreeRef curTree = tree.half(isUpper).tree;
      IterRef curIter = tree.half(isUpper).iter; // the iterator `path` names
      NodeRef curNode = program.translate(forwardWholeRequired.front(), curTree);
      bool ok = curNode.valid();
      while (ok && !isViewChainRoot(program, curNode)) {
         const IRTree& ct = program[curTree];
         if (!ct.isComposed) {
            ok = false; // an Index node's own hop should always be composed; give up otherwise
            break;
         }
         const Half next = program.halfOf(curTree, curNode);
         const NodeRef translated = program.translate(curNode, next.tree);
         if (!translated.valid()) {
            ok = false;
            break;
         }
         // The hop's other side, through that tree's own iteratedTupleSize_upper/_lower.
         factors.push_back(path + (next.upper ? ".iteratedTupleSize_lower(" : ".iteratedTupleSize_upper(") + cacheArg + ")");
         path += std::string(".") + next.member();
         curIter = next.iter;
         curTree = next.tree;
         curNode = translated;
      }
      // ...and when the terminal Index node is that view's own walked chain root (case 1), what the entry leaves open
      // below it -- its iteratedTupleSize_lower -- is counted too.
      if (ok && curTree.valid() && res.isChainBacked(program[curTree]) && curNode == program[curTree].insertedNode &&
          isNodeRequired(program, curIter, curNode))
         factors.push_back(path + ".iteratedTupleSize_lower(" + cacheArg + ")");
      if (ok) {
         std::string expr = factors.empty() ? "1" : "";
         for (size_t i = 0; i < factors.size(); ++i) {
            if (i)
               expr += " * ";
            expr += factors[i];
         }
         out << fw::fmt("size_t iteratedTupleSize_{}(bool{}) const {{ return {}; }}",
                        half, isUpper ? "" : " useCache", expr)
             << fw::endl();
         return true;
      }
   }
   return false;
}
// The half walked from its outermost Persistent cursor: every Persistent cursor of the half is fixed by this iterator's
// operator++ and passes through, and every unpinned sibling of the chain up to the half's top node is counted. False
// (deferred) where a sibling cannot be named.
bool emitPersistentWalkCount(const ViewCount& vc, bool isUpper) {
   const IRProgram& program = vc.program;
   const IRResolution& res = vc.res;
   const IRTree& tree = vc.tree;
   const IterRef iterRef = vc.iterRef;
   const LayoutMap& layout = vc.layout;
   const IRCursorPlan& plan = vc.plan;
   const std::unordered_map<NodeRef, const IRCursor*>& byNode = vc.byNode;
   const std::vector<IRCursor>& outermost = vc.outermost;
   FileWriter& out = vc.out;
   const char* half = tree.half(isUpper).member();

   const auto it = std::ranges::find_if(outermost, [&](const IRCursor& c) { return c.isUpperTree == isUpper; });
   const bool exactlyOne = it != outermost.end() &&
      std::ranges::count_if(outermost, [&](const IRCursor& c) { return c.isUpperTree == isUpper; }) == 1;
   if (!exactlyOne) {
      out << fw::fmt("// not generated yet: iteratedTupleSize_{} (non-flat difference, zero or multiple sibling Persistent cursors)", half) << fw::endl();
      return false;
   }
   const RealHalf real = resolveRealHalf(program, tree.half(isUpper).tree, tree.half(isUpper).iter, it->node);
   const NodeRef realNode = program.translate(it->node, real.tree);
   const LayoutMap realLayout = res.layout(real.tree);
   const FWContainer sizeVar = fw::fmt("size{}", tree.legacyRootId);

   // The chain's ancestors up to the half's top node, and their unpinned children off the chain. Each ancestor is
   // pinned (ForwardWhole) and read through `getiter<N>Ref()`; slots are computed in the real before-tree, which the
   // outermost cursor resolved into (a view node has no slots).
   const NodeRef topLevel = isUpper ? tree.root : tree.insertedNode;
   struct SiblingContribution {
      NodeRef viewAncestor; ///< names the `getiter<N>Ref()` method -- a view-tree node, id unrelated to realAncestor's
      NodeRef realAncestor, realSibling; ///< translated into real.tree, for childSlot
   };
   std::vector<SiblingContribution> siblingContributions;
   // Siblings below this tree's own HTV chain root, translated into the (real) lower tree: walked through the
   // current chain entry's iterator (see the sibling loop).
   std::vector<SiblingContribution> entryContributions;
   // Siblings no slot reaches, but a before-tree combinator counts exactly: delegated factors.
   std::vector<std::string> delegatedFactors;
   bool unresolvedSibling = false;
   for (NodeRef ancestor = it->node, prev = it->node; ancestor != topLevel && ancestor.valid();) {
      prev = ancestor;
      ancestor = byNode.at(ancestor)->parent;
      for (NodeRef sibling : program[ancestor].children) {
         if (sibling == prev || (layout.at(sibling).pinned && !layout.at(sibling).wrapsChainRoot))
            continue;
         // A pinned wrap of a chain its own tree walks is one alternative: factor 1.
         if (layout.at(sibling).pinned && layout.at(sibling).wrapsChainRoot && layout.at(sibling).chainWalker == IRLayout::ChainWalker::OwnTree)
            continue;
         // A child living only in the other half is that half's count, multiplied by iteratedTupleSize itself: skip it.
         const bool inTop = program.translate(sibling, tree.topTree).valid();
         const bool inLower = program.translate(sibling, tree.lowerTree).valid();
         if (inTop != inLower && inTop != isUpper)
            continue;
         // A sibling directly below this view's chain root lives in the current entry, a real lower-tree iterator: walk
         // it through that iterator.
         if (!isUpper && res.isChainBacked(tree) && ancestor == tree.insertedNode && !program[tree.lowerTree].isComposed) {
            const NodeRef realAncestor = program.translate(ancestor, tree.lowerTree);
            const NodeRef realSibling = program.translate(sibling, tree.lowerTree);
            if (realAncestor.valid() && realSibling.valid() && isNodeRequired(program, tree.lowerIter, realAncestor) &&
                res.layout(tree.lowerTree).at(realAncestor).kind == IRLayout::Kind::OwnedList) {
               entryContributions.push_back({ancestor, realAncestor, realSibling});
               continue;
            }
         }
         if (!program[sibling].isLeaf()) {
            unresolvedSibling = true;
            continue;
         }
         // `getiter<N>Ref()` of this tree's own HTV chain root is the raw `Entry* lower`, which has no slots for
         // childSlot. A real lower tree's entry is handled above; a composed one's is a view iterator whose slots this
         // walk cannot name, so the combinator is deferred.
         if (res.isChainBacked(tree) && ancestor == tree.insertedNode) {
            unresolvedSibling = true;
            continue;
         }
         const NodeRef realAncestor = program.translate(ancestor, real.tree);
         const NodeRef realSibling = program.translate(sibling, real.tree);
         if (realAncestor.valid() && realSibling.valid() && realLayout.at(realAncestor).kind == IRLayout::Kind::OwnedList) {
            siblingContributions.push_back({ancestor, realAncestor, realSibling});
            continue;
         }
         // The sibling lives in another real tree than the Persistent chain, so no childSlot names it. When it is the
         // chain root of a before-tree on this half's lineage (directly, or through `.upper` hops of views that do not
         // walk it), that tree's `iteratedTupleSize_lower` is its whole count, so delegate to it.
         {
            TreeRef cur = tree.half(isUpper).tree;
            IterRef curIter = tree.half(isUpper).iter; // the iterator `path` names
            std::string path = tree.half(isUpper).member();
            bool delegated = false;
            for (bool first = true; program[cur].isComposed; first = false) {
               const NodeRef inCur = program.translate(sibling, cur);
               if (!inCur.valid())
                  break;
               const IRTree& ct = program[cur];
               if (res.isChainBacked(ct) && inCur == ct.insertedNode) {
                  if (first || !isNodeRequired(program, curIter, inCur)) {
                     delegatedFactors.push_back(path + ".iteratedTupleSize_lower(" + (isUpper ? "0" : "useCache") + ")");
                     delegated = true;
                  }
                  break;
               }
               // Only `.upper` is an iterator to hop through: a chain-backed lower half is a raw Entry*.
               if (!isUpper || !program.halfOf(cur, inCur).upper)
                  break;
               path += ".upper";
               curIter = ct.topIter;
               cur = ct.topTree;
            }
            if (delegated)
               continue;
         }
         unresolvedSibling = true;
      }
   }
   // Deferred: an enclosing tree that calls `iteratedTupleSize` then fails to compile instead of getting a wrong size.
   // This includes a case-1 chain root with a nested Persistent cursor and an unresolved sibling: counting the whole
   // entry would overcount by the cursor's fan-out.
   if (unresolvedSibling) {
      out << fw::fmt("// not generated yet: iteratedTupleSize_{} (a sibling of the Persistent chain, outside its own subtree, that isn't a simple flat-ancestor leaf)", half) << fw::endl();
      return false;
   }

   // Every Persistent cursor of this half, translated into the outermost one's before-tree, mapped to its `iter<N>`
   // member. The view's operator++ fixes such a node at one position, so its element is read through that member, not
   // through the parent's slot, which names the whole list.
   std::unordered_map<NodeRef, FWContainer> persistentRealRefs;
   for (const IRCursor& cursor : plan.cursors)
      if (cursor.shape == CursorShape::Adopted && cursor.isUpperTree == isUpper)
         persistentRealRefs.emplace(program.translate(cursor.node, real.tree), iteratorVar(program[cursor.node]));

   out << fw::fmt("size_t iteratedTupleSize_{}([[maybe_unused]] bool useCache=true) const {{", half) << fw::endl()
       << "size_t totalSize = 0;" << fw::endl()
       << fw::fmt("size_t {} = 1;", sizeVar) << fw::endl();
   // Each sibling contributes `sizeVar *= std::get<slot>(*iterAnc<N>).size();`. `iterAnc<N>` is declared once per
   // view-level ancestor (`getiter<N>Ref()` is a call, not a member) and named by that ancestor's legacyId, the one
   // `getiter<N>Ref()` is defined on; the slot is computed against the translated real-tree copy.
   std::unordered_set<uint32_t> declaredAncestors;
   for (const SiblingContribution& contribution : siblingContributions) {
      const uint32_t viewAncestorId = program[contribution.viewAncestor].legacyId;
      if (declaredAncestors.insert(viewAncestorId).second) {
         declcheck::use(declcheck::Member::GetIterRef, tree.legacyRootId, program[iterRef].legacyId, viewAncestorId, "GenView.cpp's sibling contribution");
         out << fw::fmt("auto iterAnc{0} = getiter{0}Ref();", viewAncestorId) << fw::endl();
      }
      const uint32_t slot = childSlot(program, realLayout, contribution.realAncestor, contribution.realSibling);
      out << fw::fmt("{} *= std::get<{}>(*iterAnc{}).size();", sizeVar, slot, viewAncestorId) << fw::endl();
   }
   // Siblings delegated to a before-tree's own combinator (the sibling loop): factors like the ones above.
   for (const std::string& factor : delegatedFactors)
      out << fw::fmt("{} *= {};", sizeVar, factor) << fw::endl();
   if (!entryContributions.empty()) {
      const std::string entryValue = sizeSlot(program, tree.lowerIter) ? "std::get<1>(lower->val)" : "lower->val";
      const LayoutMap entryLayout = res.layout(tree.lowerTree);
      for (const SiblingContribution& contribution : entryContributions) {
         declcheck::use(declcheck::Member::GetIterRef, program[tree.lowerTree].legacyRootId, program[tree.lowerIter].legacyId,
                        program[contribution.realAncestor].legacyId, "GenView.cpp's chain-entry sibling contribution");
         const FWContainer element = fw::fmt("std::get<{}>(*{}.getiter{}Ref())", childSlot(program, entryLayout, contribution.realAncestor, contribution.realSibling),
                                             entryValue, program[contribution.realAncestor].legacyId);
         emitViewIteratedTupleSizeBody(program, res, tree.lowerIter, entryLayout, contribution.realSibling, {}, entryValue, element, sizeVar, out);
      }
   }
   const std::optional<std::string> realIter = realIteratorOf(program, res, *it, real);
   // LAZY: the outermost Persistent cursor sits on a ChainList of the real tree, one chain entry: the entry's own
   // count covers everything below it (emitViewIteratedTupleSizeBody's ChainList rule).
   if (realLayout.at(realNode).kind == IRLayout::Kind::ChainList)
      emitViewIteratedTupleSizeBody(program, res, real.iter, realLayout, realNode, persistentRealRefs, realIter, fw::nop(), sizeVar, out);
   else
      for (NodeRef child : program[realNode].children) {
         const FWContainer childElement = fw::fmt("std::get<{}>({}.element())", childSlot(program, realLayout, realNode, child), iteratorVar(program[it->node]));
         emitViewIteratedTupleSizeBody(program, res, real.iter, realLayout, child, persistentRealRefs, realIter, childElement, sizeVar, out);
      }
   out << fw::fmt("totalSize += {};", sizeVar) << fw::endl()
       << "return totalSize;" << fw::endl()
       << "}" << fw::endl();
   return true;
}
// `iteratedTupleSize(cache) = iteratedTupleSize_upper(cache) * iteratedTupleSize_lower(cache)`. Each half takes the first
// form that applies: the chain entries (lower half of a chain-backed view), the half's own count when everything it
// iterates there is pinned, a case-1 chain wrap's factors, else the walk from its outermost Persistent cursor.
void genViewIteratedTupleSize(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRIterator& iter = program[iterRef];
   const IUSet availableIUs = collectAvailableIUs(program, tree, layout);

   const bool upperFlat = iter.iteratedIUs.intersect(collectTreeIUs(program, tree.topTree)).difference(availableIUs).empty();
   const bool lowerFlat = iter.iteratedIUs.intersect(collectTreeIUs(program, tree.lowerTree)).difference(availableIUs).empty();
   const IRCursorPlan& plan = res.viewCursors(iterRef);
   std::unordered_map<NodeRef, const IRCursor*> byNode;
   for (const IRCursor& cursor : plan.cursors)
      byNode.emplace(cursor.node, &cursor);
   std::vector<IRCursor> outermost; // Persistent cursors whose own parent is not itself Persistent
   for (const IRCursor& cursor : plan.cursors)
      if (cursor.shape == CursorShape::Adopted && byNode.at(cursor.parent)->shape != CursorShape::Adopted)
         outermost.push_back(cursor);
   const ViewCount vc{program, res, tree, iterRef, iter, layout, plan, byNode, outermost, out};

   bool upperGenerated = true, lowerGenerated = true;
   for (const bool isUpper : {true, false}) {
      const bool flat = isUpper ? upperFlat : lowerFlat;
      const char* half = tree.half(isUpper).member();
      bool& generated = isUpper ? upperGenerated : lowerGenerated;
      if (!isUpper && res.isChainBacked(tree) && emitChainEntryCount(vc))
         continue;
      if (flat || (isUpper && isFixedByWholeUpper(vc))) {
         // The cache may reach every build-side tree, never the tree the count scans (iterableSize left position counts
         // in its slots): a view passes it to an upper that is a view, not to a real one.
         const bool passCache = !isUpper || program[tree.topTree].isComposed;
         out << fw::fmt("size_t iteratedTupleSize_{}(bool{}) const {{ return {}.iteratedTupleSize({}); }}",
                        half, passCache ? " useCache" : "", half, passCache ? "useCache" : "0")
             << fw::endl();
         continue;
      }
      if (emitChainWrapCount(vc, isUpper))
         continue;
      generated = emitPersistentWalkCount(vc, isUpper);
   }
   // Deferred when either half is: the combinator would name an undeclared function.
   if (upperGenerated && lowerGenerated)
      // `_upper(cache)`: each `_upper` decides itself whether the cache may go on (only to an upper that is a view,
      // never to the real tree the count scans); the forms that walk the upper half themselves ignore it. Moving
      // upper positions are no reason to switch it off: a cached size belongs to one element and is its whole count.
      out << "size_t iteratedTupleSize(bool cache) const { return iteratedTupleSize_upper(cache) * iteratedTupleSize_lower(cache); }" << fw::endl();
   else
      out << "// not generated yet: iteratedTupleSize (one or both of iteratedTupleSize_upper/_lower above is itself deferred)" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// The body of a view node's `get<Attribute>()`, chosen once per node by chooseGetBody.
enum class GetBody { None,
                     ChainScalar,
                     RefIterRef,
                     HalfScalar,
                     IterateWrap,
                     IterVar,
                     ParentList,
                     HalfForward,
                     ChainCursor };
// ---------------------------------------------------------------------------------------------------
// Which nodes the view iterator `iterRef` declares a `get<Attribute>()` for, memoized in IRResolution. Defined after
// emitViewDereferenceReferencesBody, whose own walk decides it.
const std::unordered_set<NodeRef>& viewDeclaredGets(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef);
// ---------------------------------------------------------------------------------------------------
// `child`'s whole list, read through `ref`'s sub-iterator at the child's slot; `cursor` defaults to `iter<ref>`. Where
// the build side fixes the child, that position is one value per IU: `iu` names the one read (default: the child's
// first) and `perIU`, if given, is set. A string, as fw::fmt keeps lvalue arguments by reference.
FWContainer listViaParentCursor(const IRProgram& program, const IRResolution& res, const IRTree& tree, NodeRef ref, NodeRef child,
                                const std::optional<std::string>& cursor = std::nullopt, const IU* iu = nullptr, bool* perIU = nullptr) {
   const std::string cursorExpr = cursor ? *cursor : "iter" + std::to_string(program[ref].legacyId);
   // `ref` and `child` are in the same half, so `ref`'s half starts the descent to a real tree
   // (`IRLayout::refs.front()` is unsafe here, see childSlot). One `translate` hop is not enough: the half can itself
   // be a view, which has no slots.
   const Half half = program.halfOf(tree.self, ref);
   const TreeRef beforeTree = resolveRealHalf(program, half.tree, half.iter, ref).tree;
   const NodeRef parentBefore = program.translate(ref, beforeTree);
   const NodeRef childBefore = program.translate(child, beforeTree);
   if (childBefore.valid()) {
      const LayoutMap beforeLayout = res.layout(beforeTree);
      // LAZY: below a ChainList the parent cursor's element is a chain entry, so the child is read through the get<>()
      // of the build-side iterator the entry stores: the child's list, or the one position each entry pins when the
      // build side steps it.
      if (beforeLayout.at(parentBefore).kind == IRLayout::Kind::ChainList) {
         const IterRef build = program[chainIndexNode(program, beforeLayout, parentBefore)].indexIter;
         const NodeRef inBuild = program.translate(childBefore, build.owner());
         if (!inBuild.valid())
            throw std::logic_error("listViaParentCursor: node " + std::to_string(program[child].legacyId) + " below ChainList " +
                                   std::to_string(program[parentBefore].legacyId) + " has no counterpart in the chain's build side");
         if (perIU != nullptr)
            *perIU = fixedByBuild(program, build, inBuild);
         return fw::fmt("{}.template get<{}>()", chainEntryIterator(program, build, fw::fmt("{}.element()", std::string(cursorExpr))),
                        pbEnumValue(program[build.owner()], iu != nullptr ? *iu : *program[inBuild].ius.front()));
      }
      return fw::fmt("std::get<{}>({}.element())", childSlot(program, beforeLayout, parentBefore, childBefore), std::string(cursorExpr));
   }
   // No slot at that depth: `ref` is a promoted former Index node whose child is another nested chain root. Its cursor
   // is built from the intermediate tree holding both, whose iterator declares a get<> for its chain root, so the
   // cursor's own get<Attribute>() forwards to it.
   return cursor ? fw::fmt("{}.template get<Attribute>()", std::string(cursorExpr)) : fw::fmt("{}.get<Attribute>()", std::string(cursorExpr));
}
// ---------------------------------------------------------------------------------------------------
// `ref`'s whole list, read through the source its parent's get<Attribute>() reads from (`parentBody`), for a node the
// view's iterator does not require and no other GetBody covers; nullopt where that source has no such list. ChainScalar
// reads the parent's slot, since `chainValue.get<iu>()` can be a scalar. `iu`/`perIU` as in listViaParentCursor.
std::optional<FWContainer> listViaParent(const IRProgram& program, const IRResolution& res, const IRTree& tree, NodeRef parent, GetBody parentBody, NodeRef ref, FWContainer chainValue,
                                         const IU* iu = nullptr, bool* perIU = nullptr) {
   switch (parentBody) {
      case GetBody::IterVar:
         return listViaParentCursor(program, res, tree, parent, ref, std::nullopt, iu, perIU);
      case GetBody::ChainScalar: {
         if (program[tree.lowerTree].isComposed)
            return std::nullopt;
         const NodeRef parentInLower = program.translate(parent, tree.lowerTree);
         const NodeRef refInLower = program.translate(ref, tree.lowerTree);
         if (!parentInLower.valid() || !refInLower.valid() || !isNodeRequired(program, tree.lowerIter, parentInLower))
            return std::nullopt;
         // LAZY: a parent that each entry of a lower-tree chain pins has no position of its own in the lower iterator,
         // hence no getiter<N>Ref(): the child is read through the current entry of its anchor, the chain the lower
         // iterator walks.
         const LayoutMap& lowerLayout = res.layout(tree.lowerTree);
         if (const ChainPosition pos = chainPosition(program, tree.lowerIter, lowerLayout, refInLower);
             pos.valid() && !hasOwnPosition(program, tree.lowerIter, lowerLayout, parentInLower)) {
            if (!pos.inBuild.valid())
               throw std::logic_error("listViaParent: node " + std::to_string(program[ref].legacyId) + " below ChainList " +
                                      std::to_string(program[pos.chain].legacyId) + " has no counterpart in the chain's build side");
            if (perIU != nullptr)
               *perIU = fixedByBuild(program, pos.build, pos.inBuild);
            return fw::fmt("{}.template get<{}>()", chainEntryIterator(program, pos.build, fw::fmt("*{}.getiter{}Ref()", std::move(chainValue), program[pos.chain].legacyId)),
                           pbEnumValue(program[pos.build.owner()], iu != nullptr ? *iu : *program[pos.inBuild].ius.front()));
         }
         // LAZY: a parent that is a ChainList of the lower tree is at one chain entry; the child is read through
         // that entry (as listViaParentCursor).
         if (lowerLayout.at(parentInLower).kind == IRLayout::Kind::ChainList) {
            const IterRef build = program[chainIndexNode(program, lowerLayout, parentInLower)].indexIter;
            const NodeRef inBuild = program.translate(refInLower, build.owner());
            if (!inBuild.valid())
               throw std::logic_error("listViaParent: node " + std::to_string(program[ref].legacyId) + " below ChainList " +
                                      std::to_string(program[parentInLower].legacyId) + " has no counterpart in the chain's build side");
            if (perIU != nullptr)
               *perIU = fixedByBuild(program, build, inBuild);
            return fw::fmt("{}.template get<{}>()", chainEntryIterator(program, build, fw::fmt("*{}.getiter{}Ref()", std::move(chainValue), program[parentInLower].legacyId)),
                           pbEnumValue(program[build.owner()], iu != nullptr ? *iu : *program[inBuild].ius.front()));
         }
         return fw::fmt("std::get<{}>(*{}.getiter{}Ref())", childSlot(program, res.layout(tree.lowerTree), parentInLower, refInLower), std::move(chainValue), program[parentInLower].legacyId);
      }
      case GetBody::IterateWrap:
         // The parent is reached through a temporary cursor of its own (GetBody::IterateWrap); the child's list is its
         // slot in that cursor's element.
         return listViaParentCursor(program, res, tree, parent, ref, "Iterate" + std::to_string(program[parent].legacyId) + "(*this)", iu, perIU);
      case GetBody::HalfScalar: {
         const NodeRef parentInTop = program.translate(parent, tree.topTree);
         const NodeRef refInTop = program.translate(ref, tree.topTree);
         if (program[tree.topTree].isComposed) {
            // A view upper half: forward iff that view declares the accessor itself (its own walk decides).
            if (!refInTop.valid() || !viewDeclaredGets(program, res, tree.topTree, tree.topIter).contains(refInTop))
               return std::nullopt;
            // That view's get<>() may hand out a value per IU (it positions the node): read each IU's own. Where it
            // hands out the list, every IU reads the same.
            if (perIU != nullptr)
               *perIU = true;
            return fw::fmt("upper.get<{}::{}>()", treeName(program[tree.topTree]), iu != nullptr ? *iu : *program[ref].ius.front());
         }
         if (!parentInTop.valid() || !refInTop.valid() || !isNodeRequired(program, tree.topIter, parentInTop) || isNodeRequired(program, tree.topIter, refInTop))
            return std::nullopt;
         return fw::fmt("upper.get<{}::{}>()", treeName(program[tree.topTree]), *program[ref].ius.front());
      }
      default:
         return std::nullopt;
   }
}
// ---------------------------------------------------------------------------------------------------
// LAZY: `ref`'s value read through the entry of a chain the view iterator walks itself, when only that entry fixes
// `ref`: the entry stores the build-side iterator, whose get<>() hands it out. The chain is `ref`'s nearest required
// ancestor; nullopt otherwise. `iu` names the IU read (default: the first). With `perIU` set, a node the entry does not
// fix yields its whole list, and `*perIU` tells which of the two it is.
std::optional<FWContainer> viaWalkedChainEntry(const IRProgram& program, const IRResolution& res, const IRTree& tree, IterRef iterRef, NodeRef ref,
                                               const IU* iu = nullptr, bool* perIU = nullptr) {
   NodeRef a = program[ref].parent;
   while (a.valid() && !isNodeRequired(program, iterRef, a))
      a = program[a].parent;
   if (!a.valid())
      return std::nullopt;
   const Half half = program.halfOf(tree.self, a);
   const TreeRef beforeTree = resolveRealHalf(program, half.tree, half.iter, a).tree;
   const NodeRef aBefore = program.translate(a, beforeTree);
   const NodeRef refBefore = program.translate(ref, beforeTree);
   if (!aBefore.valid() || !refBefore.valid())
      return std::nullopt;
   const LayoutMap& beforeLayout = res.layout(beforeTree);
   if (!beforeLayout.contains(aBefore) || beforeLayout.at(aBefore).kind != IRLayout::Kind::ChainList)
      return std::nullopt;
   const IterRef build = program[chainIndexNode(program, beforeLayout, aBefore)].indexIter;
   const NodeRef inBuild = program.translate(refBefore, build.owner());
   if (perIU != nullptr) {
      if (!inBuild.valid())
         return std::nullopt;
      *perIU = fixedByBuild(program, build, inBuild);
   } else if (!fixedByBuild(program, build, inBuild)) {
      return std::nullopt;
   }
   // The ancestor's current element: its Persistent member's, or for a Fixed one (pinned, no member) what its cursor's
   // element() reads, `*getiter<a>Ref()` -- declared before the get<>()s, unlike the cursor structs, whose element() is
   // not deduced yet here.
   const IRCursor* aCursor = cursorIn(res.viewCursors(iterRef), a);
   const std::string aElement = aCursor != nullptr && aCursor->shape == CursorShape::Adopted ? "iter" + std::to_string(program[a].legacyId) + ".element()" :
                                                                                               "(*getiter" + std::to_string(program[a].legacyId) + "Ref())";
   return fw::fmt("{}.template get<{}>()", chainEntryIterator(program, build, fw::fmt("{}", aElement)),
                  pbEnumValue(program[build.owner()], iu != nullptr ? *iu : *program[inBuild].ius.front()));
}
// ---------------------------------------------------------------------------------------------------
// What chooseGetBody decided for one node: its get<>() body and the facts the child walk reads.
struct GetChoice {
   GetBody body = GetBody::None;
   std::optional<FWContainer> parentList; ///< ParentList's expression, also for the child walk
   /// Set where parentList reads a node the chain entry's build side fixes: a value per IU, so get<>() reads each IU's
   /// own through this (viaWalkedChainEntry, or listViaParent through an entry).
   std::function<FWContainer(const IU*)> parentListPerIU;
   NodeRef chainCursor; ///< ChainCursor's cursor
   bool available = false, chainFlat = false, required = false, fixedThroughChain = false, entryFixed = false;
};
// The state emitViewDereferenceReferencesBody threads unchanged through its recursion.
struct DerefWalk {
   const IRProgram& program;
   const IRResolution& res;
   TreeRef treeRef;
   IterRef iterRef;
   const LayoutMap& layout;
   HTVMode mode;
   std::unordered_set<NodeRef>& declared;
   FileWriter& out;
};
// The get<>() body for `ref` (see emitViewDereferenceReferencesBody for the parameters).
GetChoice chooseGetBody(const DerefWalk& w, NodeRef ref, bool insideChain, NodeRef parent, GetBody parentBody, bool parentListOnly) {
   const IRProgram& program = w.program;
   const IRResolution& res = w.res;
   const IterRef iterRef = w.iterRef;
   const LayoutMap& layout = w.layout;
   const HTVMode mode = w.mode;
   const IRTree& tree = program[w.treeRef];
   const IRNode& node = program[ref];
   GetChoice choice;
   // Two resolved facts: `pinned`/`transitiveAvailable` say whether there is a before-tree value to forward,
   // `chainFlat` whether the child is still in the flat run, which the recursion asks. Under NONE all three coincide.
   const bool available = choice.available = layout.at(ref).pinned || layout.at(ref).transitiveAvailable;
   const bool chainFlat = choice.chainFlat = layout.at(ref).chainFlat;
   const bool required = choice.required = isNodeRequired(program, iterRef, ref);
   const bool isUpperTree = program.halfOf(tree.self, ref).upper;
   // HTV only: under NONE every node this would cover already has an accessor or no consumer.
   std::optional<FWContainer>& parentList = choice.parentList;
   if (viewsUseHTVChains(mode) && !required && parent.valid()) {
      bool perIU = false;
      parentList = listViaParent(program, res, tree, parent, parentBody, ref, chainEntryIterator(program, tree.lowerIter, FWContainer("lower->val")), nullptr, &perIU);
      if (parentList && perIU)
         choice.parentListPerIU = [&program, &res, &tree, parent, parentBody, ref](const IU* iu) {
            return *listViaParent(program, res, tree, parent, parentBody, ref, chainEntryIterator(program, tree.lowerIter, FWContainer("lower->val")), iu);
         };
   }
   // LAZY: a node the iterator fixes only through the entry of a chain it walks (viaWalkedChainEntry). "Fixed" is the
   // FTree's flat set for this iterator, the same set a view reading this one decides from.
   const bool fixedThroughChain = choice.fixedThroughChain = mode == HTVMode::LAZY && !required && program[iterRef].isFixed(ref);
   if (fixedThroughChain && !parentList) {
      parentList = viaWalkedChainEntry(program, res, tree, iterRef, ref);
      if (parentList)
         choice.parentListPerIU = [&program, &res, &tree, iterRef, ref](const IU* iu) { return *viaWalkedChainEntry(program, res, tree, iterRef, ref, iu); };
   }
   // LAZY: a child of a node read through the entry of a walked chain (ParentList) is read through the same entry: the
   // stored iterator's get<>() hands out its list, or its value where the entry fixes it.
   if (mode == HTVMode::LAZY && !required && !parentList && parentBody == GetBody::ParentList) {
      bool perIU = false;
      parentList = viaWalkedChainEntry(program, res, tree, iterRef, ref, nullptr, &perIU);
      if (parentList && perIU)
         choice.parentListPerIU = [&program, &res, &tree, iterRef, ref](const IU* iu) {
            bool unused = false;
            return *viaWalkedChainEntry(program, res, tree, iterRef, ref, iu, &unused);
         };
   }
   // Inside the chain, a node the chain entry's own iterator requires is one row of that entry, Reference or not: the
   // entry's get<>() for it is a scalar, and a tree materialized from this view owns the node.
   const NodeRef inEntry = insideChain ? program.translate(ref, tree.lowerTree) : NodeRef{};
   // Under LAZY also a node the entry's iterator fixes through the entries of chains it walks in turn (its flat set):
   // its get<>() hands that out as a row too.
   const bool entryFixed = choice.entryFixed = fixedByBuild(program, tree.lowerIter, inEntry);
   // Keyed on the body the parent actually got, not on `required` alone: a required chain-wrapping node whose accessor
   // is not its `iter<N>` member (e.g. IterateWrap) has no such member to forward through.
   const NodeRef chainCursor = choice.chainCursor = !viewsUseHTVChains(mode) || required || !parent.valid() ? NodeRef{} :
      parentBody == GetBody::IterVar && layout.at(parent).wrapsChainRoot                                    ? parent :
      parentBody == GetBody::ChainCursor                                                                    ? chainCursorAbove(program, iterRef, layout, ref) :
                                                                                                              NodeRef{};

   // Inside the chain a node reads `chainValue.get<>()`, unless the view requires it and it is not chainFlat: then its
   // Persistent cursor holds the alternative. A Reference reads it only if the entry fixes it, else that iterator has
   // no overload for it. The body is chosen before the template header: an `auto&` get() without a return is
   // ill-formed.
   choice.body = [&] {
      if (parentListOnly)
         return parentList ? GetBody::ParentList : GetBody::None;
      if (insideChain && (chainFlat || !required) && (node.kind != IRNode::Kind::Reference || entryFixed))
         return GetBody::ChainScalar;
      // A Reference node's get<Attribute>() is the whole referenced subtree, something mergeable
      // (`.merge(iterator.get<Attribute>())`), not a scalar: HalfScalar's `.merge(const Integer&)` does not compile.
      // `getiter<N>Ref()`, as emitViewGetIteratorRefBody's available branch.
      if (layout.at(ref).pinned && !layout.at(ref).wrapsChainRoot && node.kind == IRNode::Kind::Reference) {
         // ...unless the half is a view that declares no `getiter<N>Ref()` for the node but does declare its
         // get<Attribute>(): then forward that (HalfForward).
         if (viewsUseHTVChains(mode) && isUpperTree && program[tree.topTree].isComposed) {
            const NodeRef inTop = program.translate(ref, tree.topTree);
            if (inTop.valid() && !declaresGetIterRef(res, tree.topTree, tree.topIter, inTop) &&
                viewDeclaredGets(program, res, tree.topTree, tree.topIter).contains(inTop))
               return GetBody::HalfForward;
         }
         return GetBody::RefIterRef;
      }
      if (available)
         return GetBody::HalfScalar;
      // This node's only accessor is its own per-node cursor (`Iterate<ref>`), see wrapsChainRootViaReference.
      if (wrapsChainRootViaReference(res, iterRef, ref))
         return GetBody::IterateWrap;
      if (required)
         return GetBody::IterVar;
      if (chainCursor.valid())
         return GetBody::ChainCursor;
      if (parentList)
         return GetBody::ParentList;
      return GetBody::None;
   }();
   return choice;
}
// Emits `ref`'s get<>() with the body `choice` names, if any.
void emitGetBody(const DerefWalk& w, NodeRef ref, const GetChoice& choice) {
   const IRProgram& program = w.program;
   const IRTree& tree = program[w.treeRef];
   const IRNode& node = program[ref];
   FileWriter& out = w.out;
   const GetBody getBody = choice.body;
   const std::optional<FWContainer>& parentList = choice.parentList;
   const NodeRef chainCursor = choice.chainCursor;
   const Half nodeHalf = program.halfOf(tree.self, ref);
   const IRTree& half = program[nodeHalf.tree];
   const FWContainer halfName = nodeHalf.member();
   const FWContainer chainValue = chainEntryIterator(program, tree.lowerIter, FWContainer("lower->val"));
   if (getBody != GetBody::None) {
      w.declared.insert(ref);
      out << fw::pushSeparator("else ") << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(node)) << fw::endl();
      switch (getBody) {
         case GetBody::ChainScalar:
            for (const IU* iu : node.ius)
               out << fw::separator() << fw::fmt("if constexpr (Attribute == {0}::{1}) return {2}.get<{3}::{1}>();", pbEnum(node), iu, chainValue, treeName(program[tree.lowerTree])) << fw::endl();
            break;
         case GetBody::RefIterRef:
            // A Reference node is always a single collected node (it wraps one before-merge subtree, never
            // several merged ones), so no if-constexpr fan-out is needed the way HalfScalar's loop has.
            declcheck::use(declcheck::Member::GetIterRef, half.legacyRootId, program[nodeHalf.iter].legacyId,
                           program[node.collectedNodes.front()].legacyId, "GenView.cpp's RefIterRef get<>");
            out << fw::fmt("return {}.getiter{}Ref();", halfName, program[node.collectedNodes.front()].legacyId) << fw::endl();
            break;
         case GetBody::HalfScalar:
            for (const IU* iu : node.ius)
               out << fw::separator() << fw::fmt("if constexpr (Attribute == {0}::{1}) return {2}.get<{3}::{1}>();", pbEnum(node), iu, halfName, treeName(half)) << fw::endl();
            break;
         case GetBody::IterateWrap:
            // Constructed directly, not via `begin{legacyId}()`: this function is emitted before genViewCursors, so
            // `begin{legacyId}()`'s `auto` return type is not deducible here yet; the nested type has no such
            // ordering restriction.
            out << fw::fmt("return Iterate{0}(*this).template get<Attribute>();", node.legacyId) << fw::endl();
            break;
         case GetBody::IterVar:
            out << fw::fmt("return {}.get<Attribute>();", iteratorVar(node)) << fw::endl();
            break;
         case GetBody::ParentList:
            if (choice.parentListPerIU) {
               // One value per IU through the chain entry: each Attribute reads its own, not the first IU's.
               for (const IU* iu : node.ius)
                  out << fw::separator()
                      << fw::fmt("if constexpr (Attribute == {}::{}) return {};", pbEnum(node), iu, choice.parentListPerIU(iu))
                      << fw::endl();
            } else {
               out << fw::fmt("return {};", *parentList) << fw::endl();
            }
            break;
         case GetBody::HalfForward:
            // Per IU, as HalfScalar: the half may hand out a value per IU. Where it hands out the node's list, each
            // branch returns that same list.
            for (const IU* iu : node.ius)
               out << fw::separator() << fw::fmt("if constexpr (Attribute == {0}::{1}) return upper.get<{2}::{1}>();", pbEnum(node), iu, treeName(program[tree.topTree]))
                   << fw::endl();
            break;
         case GetBody::ChainCursor:
            out << fw::fmt("return {}.template get<Attribute>();", iteratorVar(program[chainCursor])) << fw::endl();
            break;
         case GetBody::None:
            break; // unreachable, guarded above
      }
      out << "}" << fw::endl() << fw::popSeparator();
   }
}

// `get<Attribute>()` for `ref` and, recursively, its reachable children. `insideChain`: `ref` is at or below a
// chain-backed view's insertedNode and read through the chain entry. `parent`/`parentBody`: where `ref` came from, for
// ParentList; `parentListOnly`: at most that accessor; `declared`: every node given a get<>.
void emitViewDereferenceReferencesBody(const DerefWalk& w, NodeRef ref, bool insideChain, NodeRef parent, GetBody parentBody, bool parentListOnly) {
   const IRProgram& program = w.program;
   const IRResolution& res = w.res;
   const IterRef iterRef = w.iterRef;
   const LayoutMap& layout = w.layout;
   const HTVMode mode = w.mode;
   const IRTree& tree = program[w.treeRef];
   const IRNode& node = program[ref];
   FileWriter& out = w.out;
   const GetChoice choice = chooseGetBody(w, ref, insideChain, parent, parentBody, parentListOnly);
   const GetBody getBody = choice.body;
   const bool available = choice.available, chainFlat = choice.chainFlat, required = choice.required;
   const bool fixedThroughChain = choice.fixedThroughChain, entryFixed = choice.entryFixed;
   emitGetBody(w, ref, choice);
   if (parentListOnly) {
      // Below a node fixed through a walked chain's entry, the nodes the iterator fixes the same way have accessors
      // too (viaWalkedChainEntry); the others keep at most their parent-list accessor.
      if (fixedThroughChain && getBody == GetBody::ParentList)
         for (NodeRef child : node.children)
            emitViewDereferenceReferencesBody(w, child, insideChain, ref, getBody, true);
      return;
   }

   // Below a node in the chain that is not chainFlat, only required children recurse, and only below an IterVar: they
   // have their own `iter<N>` cursor. A non-required child gets at most its ParentList accessor. Below an entry-fixed
   // ChainScalar node every child has an accessor on the entry's iterator, so the walk goes on.
   if (insideChain && !chainFlat && !(entryFixed && getBody == GetBody::ChainScalar)) {
      for (NodeRef child : node.children) {
         if (isNodeRequired(program, iterRef, child)) {
            if (getBody == GetBody::IterVar)
               emitViewDereferenceReferencesBody(w, child, insideChain, ref, getBody, false);
         } else {
            emitViewDereferenceReferencesBody(w, child, insideChain, ref, getBody, true);
         }
      }
      return;
   }

   for (NodeRef child : node.children) {
      const IRNode& childNode = program[child];
      const bool childInsideChain = insideChain || (child == tree.insertedNode && res.isChainBacked(tree));
      // Recurse for a chain wrap via Reference too: it has no scalar accessor on `half`, only its `begin<child>()`
      // cursor. Recursion keys off `chainFlat`, which crosses Index nodes, so their descendants still get the get<>()
      // an enclosing tree names.
      const bool childChainFlat = layout.at(child).chainFlat;
      // A Reference child has no scalar accessor to borrow, so the one-liner below would name an overload nobody
      // generated; its own dispatch has the Reference-aware bodies.
      const bool childIsReference = viewsUseHTVChains(mode) && childNode.kind == IRNode::Kind::Reference;
      if (childInsideChain || (layout.at(child).pinned && !layout.at(child).wrapsChainRoot) || childChainFlat ||
          isNodeRequired(program, iterRef, child) ||
          wrapsChainRootViaReference(res, iterRef, child)) {
         emitViewDereferenceReferencesBody(w, child, childInsideChain, ref, getBody, false);
      } else if (childIsReference && !required) {
         // Only where the `required` branch below does not apply: its forms already give a Reference child a working
         // accessor. For a merely available parent the child's own dispatch decides, since the before-tree declares no
         // scalar to forward.
         emitViewDereferenceReferencesBody(w, child, childInsideChain, ref, getBody, false);
      } else if (available) {
         const Half childHalfRef = program.halfOf(tree.self, child);
         const IRTree& childHalf = program[childHalfRef.tree];
         const FWContainer childHalfName = childHalfRef.member();
         w.declared.insert(child);
         // Per IU: where the half hands out a value per IU, the first IU's for every Attribute is wrong; where it
         // hands out the child's list, every branch returns that list.
         out << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(childNode)) << fw::endl() << fw::pushSeparator("else ");
         for (const IU* iu : childNode.ius)
            out << fw::separator() << fw::fmt("if constexpr (Attribute == {0}::{1}) return {2}.get<{3}::{1}>();", pbEnum(childNode), iu, childHalfName, treeName(childHalf))
                << fw::endl();
         out << "}" << fw::endl() << fw::popSeparator();
      } else if (required) {
         // A non-required child of a non-flat, required (Persistent) parent: its whole list through the parent's
         // sub-iterator (listViaParentCursor), or, where the chain entry's build side fixes the child, one value per IU
         // through the entry.
         w.declared.insert(child);
         bool perIU = false;
         const FWContainer list = listViaParentCursor(program, res, tree, ref, child, std::nullopt, nullptr, &perIU);
         if (!perIU) {
            out << fw::fmt("template <{} Attribute> auto& get() const {{ return {}; }}", pbEnum(childNode), list) << fw::endl();
         } else {
            out << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(childNode)) << fw::endl() << fw::pushSeparator("else ");
            for (const IU* iu : childNode.ius)
               out << fw::separator()
                   << fw::fmt("if constexpr (Attribute == {}::{}) return {};", pbEnum(childNode), iu, listViaParentCursor(program, res, tree, ref, child, std::nullopt, iu))
                   << fw::endl();
            out << "}" << fw::endl() << fw::popSeparator();
         }
      } else if (viewsUseHTVChains(mode) && ((getBody == GetBody::IterVar && layout.at(ref).wrapsChainRoot) || getBody == GetBody::ChainCursor)) {
         // Below a chain cursor (chainCursorAbove): the child's own dispatch takes GetBody::ChainCursor.
         emitViewDereferenceReferencesBody(w, child, childInsideChain, ref, getBody, false);
      } else {
         out << fw::fmt("// not generated yet: get<{}> through {}'s own fresh sub-iterator", pbEnum(childNode), iteratorVar(node)) << fw::endl();
      }
   }
}
void genViewDereferenceReferences(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef, const LayoutMap& layout, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   std::unordered_set<NodeRef> declared;
   const DerefWalk w{program, res, treeRef, iterRef, layout, mode, declared, out};
   emitViewDereferenceReferencesBody(w, tree.root, false, NodeRef{}, GetBody::None, false);
}
// ---------------------------------------------------------------------------------------------------
// The same walk as genViewDereferenceReferences, into a discarded stream -- so "does this view declare get<> for
// node X" has exactly one answer, the emitter's own, rather than a mirror of its branches that could drift.
const std::unordered_set<NodeRef>& viewDeclaredGets(const IRProgram& program, const IRResolution& res, TreeRef treeRef, IterRef iterRef) {
   if (const auto* known = res.viewDeclaredGets(iterRef))
      return *known;
   std::stringstream discarded;
   FileWriter sink(discarded);
   std::unordered_set<NodeRef> declared;
   const DerefWalk w{program, res, treeRef, iterRef, res.layout(treeRef), res.mode(), declared, sink};
   emitViewDereferenceReferencesBody(w, program[treeRef].root, false, NodeRef{}, GetBody::None, false);
   return res.storeViewDeclaredGets(iterRef, std::move(declared));
}
// ---------------------------------------------------------------------------------------------------
// `auto operator*() const { ...; return std::tie(...); }`: every required node contributes its own iterated IUs, not
// just the root.
void emitViewDereferenceBody(const IRProgram& program, TreeRef treeRef, IterRef iterRef, NodeRef ref, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[ref];
   const IRIterator& iter = program[iterRef];
   for (const IU* iu : node.ius)
      if (iter.iteratedIUs.contains(iu))
         out << fw::fmt("auto& {0} = get<{1}::{0}>();", iu, treeName(tree)) << fw::endl();
   for (NodeRef child : node.children)
      if (isNodeRequired(program, iterRef, child))
         emitViewDereferenceBody(program, treeRef, iterRef, child, out);
}
void genViewDereference(const IRProgram& program, TreeRef treeRef, IterRef iterRef, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRIterator& iter = program[iterRef];
   out << "auto operator*() const {" << fw::endl();
   emitViewDereferenceBody(program, treeRef, iterRef, tree.root, out);
   out << fw::fmt("return std::tie({});", fw::iter(iter.iteratedIUs)) << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genViewIteratorStruct(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, HTVMode mode, const IRResolution& res, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   for (const IRIterator& iter : tree.iterators) {
      const IterRef iterRef = iter.self;
      out << fw::fmt("struct FactorizedIterator{} {{", iter.legacyId) << fw::endl()
          << "/*" << fw::verbosity(false) << fw::endl();
      printIteratorGraphviz(program, iterRef, out);
      out << "*/" << fw::verbosity(true) << fw::endl()
          // Not const: a node wrapping an upstream view's HTV chain root steps that view's iterator through `upper`
          // (the ChainRoot cursor kind, through a RefCursor), and a reference member keeps its declared constness
          // whatever holds it.
          << fw::fmt("{}::FactorizedIterator{}& upper;", treeName(program[tree.topTree]), program[tree.topIter].legacyId) << fw::endl();
      if (res.isChainBacked(tree)) {
         // No materialization, no per-node storage: the chain position is two raw pointers on this iterator, held
         // like `upper`/`lower` of an ordinary view.
         emitChainHashtableType(program, tree, out);
         out << "HashtableType& ht;" << fw::endl()
             << "HashtableType::Entry* lower;" << fw::endl()
             // The head of the chain `lower` walks: `lower` moves as this iterator steps (genViewIncrement), and a
             // sibling position that restarts the chain from the top starts here.
             << "HashtableType::Entry* lowerBegin;" << fw::endl();
         if (usesDoneSentinel(res, tree, iterRef))
            out << "bool done = false; ///< this iterator's single row is consumed -- see usesDoneSentinel" << fw::endl();
      } else {
         out << fw::fmt("const {}::{}& lower;", treeName(program[tree.lowerTree]), lowerIteratorName(program, tree)) << fw::endl();
      }
      genViewAdditionalIterators(program, res, iterRef, out);
      genViewConstructor(program, res, treeRef, iterRef, out);
      genViewIncrement(program, res, iterRef, mode, out);
      genViewIsLast(program, res, treeRef, iterRef, layout, mode, out);
      out << fw::endl();
      genViewGetIteratorRef(program, res, treeRef, iterRef, layout, mode, out);
      out << fw::endl();
      genViewIteratedTupleSize(program, res, treeRef, iterRef, layout, out);
      genViewDereferenceReferences(program, res, treeRef, iterRef, layout, mode, out);
      out << fw::endl();
      genViewDereference(program, treeRef, iterRef, out);
      out << fw::endl();
      // Last, after every member Iterate<N>'s bodies call, as at GenIterator.cpp's genCursors call site.
      genViewCursors(program, iterRef, res, out);
      out << "};" << fw::endl()
          << fw::endl();
      // FTreeUtil::getQualifiedHashtableViewName names a chain-backed view's iterator `FactorizedHashtableView<N>`. An
      // alias, not a rename: every emitter here spells it `FactorizedIterator<N>`.
      if (res.isChainBacked(tree))
         out << fw::fmt("using FactorizedHashtableView{0} = FactorizedIterator{0};", iter.legacyId) << fw::endl()
             << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
FWContainer factDB::gen::chainOwnerStart(const IRProgram& program, const std::string& base, const WalkedChain& walked) {
   std::string view = base;
   for (int i = 0; i != walked.hops; ++i)
      view += view.empty() ? "upper" : ".upper";
   return fw::fmt("{}.begin{}().restart()", view, program[walked.chainRoot].legacyId);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::emitChainWalkOpening(const IRResolution& res, IterRef halfIter, NodeRef nodeInHalf, bool readsIterator, const char* walk, TreeRef walkTree,
                                       NodeRef node, NodeRef chainRoot, const std::string& base, const FWContainer& loopVar, FileWriter& out) {
   const IRProgram& program = res.program();
   const WalkedChain walked = chainToRewind(res, halfIter, nodeInHalf, readsIterator, walk, walkTree);
   const std::string who = std::string(walk) + " of FactorizedTable" + std::to_string(program[walkTree].legacyRootId);
   if (walked.chainTree != chainRoot.owner() || walked.chainRoot != chainRoot)
      throw std::logic_error(who + ": the walk over node " + std::to_string(program[node].legacyId) + " traces to chain root " +
                             std::to_string(program[walked.chainRoot].legacyId) + " of FactorizedTable" + std::to_string(program[walked.chainTree].legacyRootId) +
                             ", not to " + std::to_string(program[chainRoot].legacyId) + " of FactorizedTable" + std::to_string(program[chainRoot.owner()].legacyRootId));
   requireSoleChainOwner(res, halfIter, walked.hops, walked, who);
   res.noteChainOwner(walked, who + " over node " + std::to_string(program[node].legacyId) + " (reads FactorizedTable" + std::to_string(program[halfIter.owner()].legacyRootId) + "::FactorizedIterator" + std::to_string(program[halfIter].legacyId) + ")");
   out << fw::fmt("for (auto {0} = {1}; !{0}.isLast(); ++{0}) {{", loopVar, chainOwnerStart(program, base, walked)) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
