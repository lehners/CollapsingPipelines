#include "factDB/newftree/gen/GenIterator.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenCursor.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/newftree/ir/IRGraphviz.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <unordered_set>
#include <vector>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// Iterator members not generated yet, listed in the struct's comment: none.
constexpr const char* notGeneratedIteratorMembers = "";
// ---------------------------------------------------------------------------------------------------
// The build side's list of `pos`'s node in the element the chain entry `entry` (a hashtable value) points to, read
// through the entry's own get<Attribute>() -- the expression the build side's own cursor for that node begins from.
FWContainer entryList(const IRProgram& program, const ChainPosition& pos, FWContainer entry) {
   return fw::fmt("{}.template get<{}>()", chainEntryIterator(program, pos.build, std::move(entry)), factDB::gen::pbEnumValue(program[pos.build.owner()], *program[pos.inBuild].ius.front()));
}
// ---------------------------------------------------------------------------------------------------
// The list `child` begins from, reading its parent's position through `prefix` ("" for this iterator's own
// members, "i." for one being built): normally its slot in the parent's element. Below a ChainList nothing has a
// slot here (IRChainQuery.hpp): a node this iterator owns there begins from the build side's list in the current
// chain entry's element, and any other node there is pinned by the entry and begins from nothing (nop).
FWContainer childListOf(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef parent, NodeRef child, const char* prefix) {
   if (const ChainPosition pos = chainPosition(program, iter, layout, child); pos.valid()) {
      if (!ownsBelowChain(program, iter, layout, child))
         return fw::nop();
      // Below another owned node: its list is in that node's element, which is the build side's, at the build side's
      // slot.
      if (parent != pos.chain && ownsBelowChain(program, iter, layout, parent)) {
         const NodeRef parentInBuild = program.translate(parent, pos.build.owner());
         const auto& buildChildren = program[parentInBuild].children;
         const auto it = std::find(buildChildren.begin(), buildChildren.end(), pos.inBuild);
         return fw::fmt("std::get<{}>(*{}{})", resolveSlots(program[parentInBuild]).children[static_cast<size_t>(it - buildChildren.begin())], prefix,
                        iteratorVar(program[parent]));
      }
      return entryList(program, pos, fw::fmt("*{}{}", prefix, iteratorVar(program[pos.chain])));
   }
   return fw::fmt("std::get<{}>(*{}{})", childSlot(program, layout, parent, child), prefix, iteratorVar(program[parent]));
}
// ---------------------------------------------------------------------------------------------------
// The list of `child`, a node below a ChainList, in the element `element` of its parent: a chain entry when the
// parent is a ChainList (read through the entry's own get<>(), entryList), else one element of the build side's list
// of an owned plain node, at the build side's slot.
FWContainer ownedChildList(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef parent, NodeRef child, FWContainer element) {
   const ChainPosition pos = chainPosition(program, iter, layout, child);
   if (layout.at(parent).kind == IRLayout::Kind::ChainList || pinnedByEntry(program, iter, layout, parent))
      return entryList(program, pos, std::move(element));
   const NodeRef parentInBuild = program.translate(parent, pos.build.owner());
   const auto& kids = program[parentInBuild].children;
   const auto idx = static_cast<size_t>(std::find(kids.begin(), kids.end(), pos.inBuild) - kids.begin());
   return fw::fmt("std::get<{}>({})", resolveSlots(program[parentInBuild]).children.at(idx), std::move(element));
}
// ---------------------------------------------------------------------------------------------------
FWContainer entryPositions(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef chain, const std::string& entry);
// ---------------------------------------------------------------------------------------------------
// The positions the owned node `child` takes in its list `list` (an expression): the list's length, or for an inner
// ChainList whose entries own children, the sum of the positions each of its entries contributes.
FWContainer listPositions(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef child, FWContainer list) {
   if (!hasWeightedPositions(program, iter, layout, child))
      return fw::fmt("{}.size()", std::move(list));
   const std::string entry = "chainEntry" + std::to_string(program[child].legacyId);
   return fw::fmt("[&] {{ size_t n = 0; for (const auto& {} : {}) n += {}; return n; }}()", entry, std::move(list), entryPositions(program, iter, layout, child, entry));
}
// ---------------------------------------------------------------------------------------------------
// The positions one element `entry` of the owned node `chain` (a chain entry, or an element of an owned plain node)
// contributes to this iterator: the product of its owned children's positions (listPositions), 1 when it owns none
// (the element pins everything below it).
FWContainer entryPositions(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef chain, const std::string& entry) {
   FWContainer product = fw::fmt("1");
   for (NodeRef child : ownedChainChildren(program, iter, layout, chain))
      product = fw::fmt("{} * {}", std::move(product), listPositions(program, iter, layout, child, ownedChildList(program, iter, layout, chain, child, fw::fmt("{}", entry))));
   return product;
}
// ---------------------------------------------------------------------------------------------------
// The flat tuples the node `child`'s whole list `list` below a ChainList stands for, as its build side counts them:
// its length for a leaf, the sum of its entries' own counts for an inner ChainList (emitChainListTupleCount), and for
// a plain node with children the sum over its elements of the product of its children's tuples.
FWContainer listTuples(const IRProgram& program, const IRResolution& res, IterRef iter, const LayoutMap& layout, NodeRef child, FWContainer list) {
   if (layout.at(child).kind != IRLayout::Kind::ChainList) {
      if (program[child].isLeaf())
         return fw::fmt("{}.size()", std::move(list));
      const std::string element = "element" + std::to_string(program[child].legacyId);
      FWContainer product = fw::fmt("1");
      for (NodeRef grandchild : program[child].children)
         product = fw::fmt("{} * {}", std::move(product), listTuples(program, res, iter, layout, grandchild, ownedChildList(program, iter, layout, child, grandchild, fw::fmt("{}", element))));
      return fw::fmt("[&] {{ size_t n = 0; for (const auto& {0} : {1}) n += {2}; return n; }}()", element, std::move(list), std::move(product));
   }
   if (chainSumCached(program, res, layout, child))
      return cachedChainListTuples(program, chainBuild(program, layout, child), std::move(list), program[child].legacyId);
   const std::string entry = "chainEntry" + std::to_string(program[child].legacyId);
   return fw::fmt("[&] {{ size_t n = 0; for (const auto& {0} : {1}) n += {2}; return n; }}()", entry, std::move(list),
                  chainEntryTuples(program, chainBuild(program, layout, child), fw::fmt("{}", entry)));
}
// ---------------------------------------------------------------------------------------------------
// The flat tuples below the owned node `ref` at its current position. A plain node multiplies its children's tuples,
// each fixed again where this iterator owns it. An inner ChainList does the same when its entry's count factorizes
// (entryTuplesFactorize), else it divides the owned children's whole lists out of the entry's count and multiplies the
// tuples at their positions back in.
FWContainer fixedPlainTuples(const IRProgram& program, const IRResolution& res, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   if (layout.at(ref).kind == IRLayout::Kind::ChainList && entryTuplesFactorize(program, iter, layout, ref)) {
      FWContainer product = fw::fmt("1");
      for (NodeRef child : program[ref].children) {
         if (!ownsBelowChain(program, iter, layout, child))
            product = fw::fmt("{} * {}", std::move(product), listTuples(program, res, iter, layout, child, ownedChildList(program, iter, layout, ref, child, fw::fmt("*{}", iteratorVar(program[ref])))));
         else if (!program[child].isLeaf() || layout.at(child).kind == IRLayout::Kind::ChainList)
            product = fw::fmt("{} * {}", std::move(product), fixedPlainTuples(program, res, iter, layout, child));
      }
      return product;
   }
   if (layout.at(ref).kind == IRLayout::Kind::ChainList) {
      FWContainer divisor = fw::fmt("1");
      FWContainer product = fw::fmt("1");
      for (NodeRef child : ownedChainChildren(program, iter, layout, ref)) {
         divisor = fw::fmt("{} * {}", std::move(divisor), listTuples(program, res, iter, layout, child, ownedChildList(program, iter, layout, ref, child, fw::fmt("*{}", iteratorVar(program[ref])))));
         if (!program[child].isLeaf() || layout.at(child).kind == IRLayout::Kind::ChainList)
            product = fw::fmt("{} * {}", std::move(product), fixedPlainTuples(program, res, iter, layout, child));
      }
      return fw::fmt("({} / ({}) * {})", chainEntryTuples(program, chainBuild(program, layout, ref), fw::fmt("*{}", iteratorVar(program[ref]))), std::move(divisor), std::move(product));
   }
   FWContainer product = fw::fmt("1");
   for (NodeRef child : program[ref].children) {
      if (!ownsBelowChain(program, iter, layout, child))
         product = fw::fmt("{} * {}", std::move(product), listTuples(program, res, iter, layout, child, ownedChildList(program, iter, layout, ref, child, fw::fmt("*{}", iteratorVar(program[ref])))));
      else if (!program[child].isLeaf() || layout.at(child).kind == IRLayout::Kind::ChainList)
         product = fw::fmt("{} * {}", std::move(product), fixedPlainTuples(program, res, iter, layout, child));
   }
   return product;
}
// ---------------------------------------------------------------------------------------------------
void emitVar(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, bool isRoot, const FWContainer& prefix,
             std::optional<uint32_t> handleStorageTree, FileWriter& out) {
   const IRNode& node = program[ref];
   if (isRoot || hasOwnPosition(program, iter, layout, ref)) {
      if (handleStorageTree)
         declcheck::declare(declcheck::Member::HandleSlot, *handleStorageTree, 0, node.legacyId);
      if (prefix.isNOP()) // a member of FactorizedIterator<N>T<Pinned>: a list cursor, or in the pinned instance its element
         out << fw::fmt("CursorOf<Pinned, {}> iter{} = {{}};", listTypeName(node), node.legacyId) << fw::endl();
      else
         out << fw::fmt("{}::{}::Iterator iter{} = {{}};", prefix, listTypeName(node), node.legacyId) << fw::endl();
   }
   // Only children that reach a position of their own in this iterator; a subtree without one has no variable.
   for (NodeRef child : node.children)
      if (reachesOwnPosition(program, iter, layout, child))
         emitVar(program, iter, layout, child, false, prefix, handleStorageTree, out);
}
// ---------------------------------------------------------------------------------------------------
// The member-init entries of both constructors (handle and copy): `currentList` is `ref`'s list (nop for the root,
// whose entry the caller writes), each required child begins from its parent's element.
void emitConstructorBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, bool copyConstructor, const FWContainer& currentList, FileWriter& out) {
   const IRNode& node = program[ref];
   if (!currentList.isNOP()) {
      if (copyConstructor)
         out << fw::separator() << fw::fmt("{0}(other.{0})", iteratorVar(node));
      else
         out << fw::separator() << fw::fmt("{}({}.begin())", iteratorVar(node), currentList);
   }
   for (NodeRef child : node.children) {
      if (reachesOwnPosition(program, iter, layout, child)) {
         FWContainer childList = childListOf(program, iter, layout, ref, child, "");
         emitConstructorBody(program, iter, layout, child, copyConstructor, childList, out);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// fromReferencedIterator's body: a node the referenced iterator tracks copies its cursor, any other required node
// begins from its slot as in the constructor. Writes the local `i`, a standalone value.
void emitFromReferencedIteratorBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, bool isRoot, const FWContainer& currentList, FileWriter& out) {
   const IRNode& node = program[ref];
   if (!isRoot && hasOwnPosition(program, iter, layout, ref)) {
      if (isNodeRequiredByReferenceIterator(program, iter, ref))
         out << fw::fmt("i.{0} = r.get{0}();", iteratorVar(node)) << fw::endl();
      else if (!currentList.isNOP())
         out << fw::fmt("i.{} = {}.begin();", iteratorVar(node), currentList) << fw::endl();
   }
   for (NodeRef child : node.children) {
      if (reachesOwnPosition(program, iter, layout, child)) {
         FWContainer childList = childListOf(program, iter, layout, ref, child, "i.");
         emitFromReferencedIteratorBody(program, iter, layout, child, false, childList, out);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// `currentList` is `ref`'s unbegun list (the root's is `t.cl`); a required node's children are begun only behind an
// `if (!i.isLast())` guard, never off an invalid parent cursor.
void emitBeginBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, bool isRoot, const FWContainer& currentList, FileWriter& out) {
   const IRNode& node = program[ref];
   // A node each entry pins has no position here: only the owned nodes below it are begun.
   const bool own = isRoot || hasOwnPosition(program, iter, layout, ref);
   if (own)
      out << fw::fmt("i.{} = {}.begin(){};", iteratorVar(node), currentList, isRoot ? " + offset" : "") << fw::endl()
          << "if (!i.isLast()) [[likely]] {" << fw::endl();
   for (NodeRef child : node.children) {
      if (reachesOwnPosition(program, iter, layout, child)) {
         FWContainer childList = childListOf(program, iter, layout, ref, child, "i.");
         emitBeginBody(program, iter, layout, child, false, childList, out);
      }
   }
   if (own)
      out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void emitIsLastBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, FileWriter& out) {
   const IRNode& node = program[ref];
   if (hasOwnPosition(program, iter, layout, ref)) // without chains, the same as isNodeRequired
      out << fw::separator() << fw::fmt("{}.isLast()", iteratorVar(node));
   for (NodeRef child : node.children)
      if (reachesOwnPosition(program, iter, layout, child))
         emitIsLastBody(program, iter, layout, child, out);
}
// ---------------------------------------------------------------------------------------------------
void emitGetIteratorVariableBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, FileWriter& out) {
   const IRNode& node = program[ref];
   if (ref == program[iter.owner()].root || hasOwnPosition(program, iter, layout, ref)) {
      declcheck::declare(declcheck::Member::GetIterRef, program[iter.owner()].legacyRootId, program[iter].legacyId, node.legacyId);
      out << fw::fmt("auto get{0}() const {{ return {0}; }}", iteratorVar(node)) << fw::endl()
          << fw::fmt("auto& get{0}Ref() const {{ return {0}; }}", iteratorVar(node)) << fw::endl();
   }
   for (NodeRef child : node.children)
      if (reachesOwnPosition(program, iter, layout, child))
         emitGetIteratorVariableBody(program, iter, layout, child, out);
}
// ---------------------------------------------------------------------------------------------------
// The nodes the iterator steps (required, not fixed by a referenced iterator), in preorder, recursing past fixed ones.
// Walked back to front: the deepest is the fastest digit.
void collectVariableNodes(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, std::vector<NodeRef>& order) {
   const bool own = ref == program[iter.owner()].root || hasOwnPosition(program, iter, layout, ref);
   if (own && !isFixedForIncrement(program, iter, ref))
      order.push_back(ref);
   for (NodeRef child : program[ref].children)
      if (reachesOwnPosition(program, iter, layout, child))
         collectVariableNodes(program, iter, layout, child, order);
}
// ---------------------------------------------------------------------------------------------------
void collectContainedNodes(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, std::vector<NodeRef>& contained) {
   if (ref == program[iter.owner()].root || hasOwnPosition(program, iter, layout, ref))
      contained.push_back(ref);
   for (NodeRef child : program[ref].children)
      if (reachesOwnPosition(program, iter, layout, child))
         collectContainedNodes(program, iter, layout, child, contained);
}
// ---------------------------------------------------------------------------------------------------
// order[idx]'s wraparound check with order[idx-1] nested in its loop body: a mixed-radix counter, deepest digit
// first. ++rootIncs fires only for the tree root itself, which need not be order[0].
void emitIncrementStep(const IRProgram& program, IterRef iter, const LayoutMap& layout, const std::vector<NodeRef>& order, size_t idx, const std::vector<NodeRef>& contained, FileWriter& out) {
   const NodeRef ref = order[idx];
   const IRNode& node = program[ref];
   const bool isTreeRoot = !node.parent.valid();

   out << fw::fmt("if (!{0}.isLast()) {{ ++{0};{1} }}", iteratorVar(node), isTreeRoot ? " ++rootIncs;" : "") << fw::endl()
       << fw::fmt("while ({}.isLast()) {{", iteratorVar(node)) << fw::endl();

   if (idx == 0) {
      // Every digit wrapped: force every contained node, also the fixed ones, to report its end.
      for (NodeRef f : contained)
         out << fw::fmt("{}.setEnd();", iteratorVar(program[f])) << fw::endl();
      out << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl();
   } else {
      emitIncrementStep(program, iter, layout, order, idx - 1, contained, out);
      out << fw::fmt("{} = {}.begin();", iteratorVar(node), childListOf(program, iter, layout, node.parent, ref, "")) << fw::endl();
   }
   out << "}" << fw::endl()
       << fw::fmt("assert(!{}.isLast());", iteratorVar(node)) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void emitEqualityBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const char* op, FileWriter& out) {
   const IRNode& node = program[ref];
   if (hasOwnPosition(program, iter, layout, ref))
      out << fw::separator() << fw::fmt("{0} {1} other.{0}", iteratorVar(node), op);
   for (NodeRef child : node.children)
      if (reachesOwnPosition(program, iter, layout, child))
         emitEqualityBody(program, iter, layout, child, op, out);
}
// ---------------------------------------------------------------------------------------------------
void emitIsSubtreeEmptyBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, FileWriter& out) {
   const IRNode& node = program[ref];
   // LAZY: a ChainList entry is never empty -- the build side skips empty subtrees before it inserts a position
   // into the hashtable -- and its first tuple element is the hashtable value's cache slot, not a subtree size.
   if (layout.at(ref).kind == IRLayout::Kind::ChainList)
      return;
   if (hasOwnPosition(program, iter, layout, ref) && !node.isLeaf() && hasChildWithoutOwnPosition(program, iter, layout, ref))
      out << fw::separator() << fw::fmt("std::get<0>(*{}) == 0", iteratorVar(node));
   for (NodeRef child : node.children)
      if (reachesOwnPosition(program, iter, layout, child))
         emitIsSubtreeEmptyBody(program, iter, layout, child, out);
}
// ---------------------------------------------------------------------------------------------------
// Zeroes the cached size slot of every node the iterator caches at (required nodes only).
void emitClearCachedTupleSizeBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& currentList, FileWriter& out) {
   // A chain entry's slot 0 is its hashtable's size slot; without one nothing below is cached either.
   if (layout.at(ref).kind == IRLayout::Kind::ChainList && !sizeSlot(program, chainBuild(program, layout, ref)))
      return;
   const IRNode& node = program[ref];
   out << fw::fmt("for (auto& iterClear{} : {}) {{", node.legacyId, currentList) << fw::endl()
       << fw::fmt("std::get<0>(iterClear{}) = 0;", node.legacyId) << fw::endl();
   // Below a ChainList lies the build side's storage, not this tree's: nothing there is cleared from here.
   const bool chain = layout.at(ref).kind == IRLayout::Kind::ChainList;
   for (NodeRef child : node.children) {
      if (chain || !hasOwnPosition(program, iter, layout, child))
         continue;
      FWContainer childList = fw::fmt("std::get<{}>(iterClear{})", childSlot(program, layout, ref, child), node.legacyId);
      emitClearCachedTupleSizeBody(program, iter, layout, child, childList, out);
   }
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Whether `ref`'s subtree count is cached in its element's slot 0 (cachesSubtreeCount, when count(*) caching is on). For a
// ChainList the element is a chain entry, whose slot 0 exists only where its hashtable has the size slot (sizeSlot).
bool iteratedTupleSizeCaches(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   if (layout.at(ref).kind == IRLayout::Kind::ChainList && !sizeSlot(program, chainBuild(program, layout, ref)))
      return false;
   return SettingBase::getSetting<bool>("codegen.cacheCountStar")->get() && cachesSubtreeCount(program, iter, layout, ref);
}
// ---------------------------------------------------------------------------------------------------
// Whether one element's count of `ref` is memoized in its slot 0: only at or below a Reference node (other scanned
// elements share its elements) with no position of this iterator in its subtree. Independent of the caller's useCache,
// which only keeps the scanned tree's own slots out; shared trees are cleared before the count (CodegenFactorized.cpp).
// Threads fill a shared slot concurrently: relaxed atomics.
bool sharedElementCaches(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref) {
   if (!SettingBase::getSetting<bool>("codegen.cacheCountStar")->get())
      return false;
   bool shared = false;
   for (NodeRef cur = ref; cur.valid(); cur = program[cur].parent)
      shared |= program[cur].kind == IRNode::Kind::Reference;
   if (!shared)
      return false;
   std::vector<NodeRef> todo{ref};
   while (!todo.empty()) {
      const NodeRef cur = todo.back();
      todo.pop_back();
      if (hasOwnPosition(program, iter, layout, cur))
         return false;
      todo.insert(todo.end(), program[cur].children.begin(), program[cur].children.end());
   }
   return true;
}
// ---------------------------------------------------------------------------------------------------
// Opens `ref`'s useCache-guarded cache lookup if it caches; returns the variable to multiply into (the staging
// variable, or `sizeVar`). Pair with emitIteratedTupleSizeCacheClose.
FWContainer emitIteratedTupleSizeCacheOpen(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& sizeVar, FileWriter& out) {
   // FWContainer's copy ctor only binds a non-const lvalue, so returning a parameter/local straight isn't
   // possible with two live return paths (NRVO can't apply) -- fw::fmt("{}", x) builds a fresh owned copy.
   if (!iteratedTupleSizeCaches(program, iter, layout, ref))
      return fw::fmt("{}", sizeVar);
   const size_t cachedSizeVarId = program[ref].legacyId;
   // Relaxed atomics: every writer stores the same count of a finished tree, and a reader seeing 0 counts again.
   out << fw::fmt("if (const size_t cached{0} = useCache ? std::atomic_ref(std::get<0>(*{1})).load(std::memory_order_relaxed) : 0; cached{0} != 0) {{",
                  cachedSizeVarId, iteratorVar(program[ref]))
       << fw::endl()
       << fw::fmt("  {} *= cached{};", sizeVar, cachedSizeVarId) << fw::endl()
       << "} else {" << fw::endl()
       << fw::fmt("  size_t size{}PL = 1;", cachedSizeVarId) << fw::endl();
   return fw::fmt("size{}PL", cachedSizeVarId);
}
// ---------------------------------------------------------------------------------------------------
void emitIteratedTupleSizeCacheClose(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& sizeVar, FileWriter& out) {
   if (!iteratedTupleSizeCaches(program, iter, layout, ref))
      return;
   const FWContainer cachedSizeVar = fw::fmt("size{}PL", program[ref].legacyId);
   out << fw::fmt("  if (useCache) std::atomic_ref(std::get<0>(*{})).store({}, std::memory_order_relaxed);", iteratorVar(program[ref]), cachedSizeVar) << fw::endl()
       << fw::fmt("  {} *= {};", sizeVar, cachedSizeVar) << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void emitIteratedTupleSizeBody(const IRProgram& program, const IRResolution& res, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& currentList, const FWContainer& sizeVar, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
// Multiplies the contribution of each child of `ref` into `sizeVar`; `elementExpr` is `ref`'s current element.
void emitFixedNodeChildren(const IRProgram& program, const IRResolution& res, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& elementExpr, const FWContainer& sizeVar, FileWriter& out) {
   for (NodeRef child : program[ref].children) {
      FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, ref, child), elementExpr);
      emitIteratedTupleSizeBody(program, res, iter, layout, child, childList, sizeVar, out);
   }
}
// ---------------------------------------------------------------------------------------------------
// The flat tuples below `ref`, over every child, required or not: a node with a position reads its element from
// `iter<N>`, any other sums over its list with a local loop variable.
void emitIteratedTupleSizeBody(const IRProgram& program, const IRResolution& res, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& currentList, const FWContainer& sizeVar, FileWriter& out) {
   const IRNode& node = program[ref];
   const FWContainer innerSizeVar = emitIteratedTupleSizeCacheOpen(program, iter, layout, ref, sizeVar, out);

   if (hasOwnPosition(program, iter, layout, ref) && layout.at(ref).kind == IRLayout::Kind::ChainList && !node.isLeaf()) {
      // A positioned ChainList: everything below is the current entry's. When the entry's count is the product over
      // its children (entryTuplesFactorize), multiply the unowned children's whole lists; otherwise take the entry's
      // count and divide the owned children's whole lists out. Owned children are multiplied in at their positions.
      if (entryTuplesFactorize(program, iter, layout, ref)) {
         for (NodeRef child : node.children)
            if (!ownsBelowChain(program, iter, layout, child))
               out << fw::fmt("{} *= {};", innerSizeVar, listTuples(program, res, iter, layout, child, ownedChildList(program, iter, layout, ref, child, fw::fmt("*{}", iteratorVar(node))))) << fw::endl();
      } else {
         FWContainer ownedTuples = fw::fmt("1");
         for (NodeRef child : ownedChainChildren(program, iter, layout, ref))
            ownedTuples = fw::fmt("{} * {}", std::move(ownedTuples), listTuples(program, res, iter, layout, child, entryList(program, chainPosition(program, iter, layout, child), fw::fmt("*{}", iteratorVar(node)))));
         out << fw::fmt("{} *= {} / ({});", innerSizeVar, chainEntryTuples(program, chainBuild(program, layout, ref), fw::fmt("*{}", iteratorVar(node))), std::move(ownedTuples)) << fw::endl();
      }
      for (NodeRef child : ownedChainChildren(program, iter, layout, ref)) {
         // An owned plain node with children is fixed at one element: the tuples below it there are multiplied back in.
         if (layout.at(child).kind != IRLayout::Kind::ChainList && !program[child].isLeaf())
            out << fw::fmt("{} *= {};", innerSizeVar, fixedPlainTuples(program, res, iter, layout, child)) << fw::endl();
         if (layout.at(child).kind != IRLayout::Kind::ChainList)
            continue;
         if (program[child].isLeaf())
            out << fw::fmt("{} *= {};", innerSizeVar, chainEntryTuples(program, chainBuild(program, layout, child), fw::fmt("*{}", iteratorVar(program[child])))) << fw::endl();
         else
            emitIteratedTupleSizeBody(program, res, iter, layout, child, fw::nop(), innerSizeVar, out);
      }
   } else if (hasOwnPosition(program, iter, layout, ref)) {
      emitFixedNodeChildren(program, res, iter, layout, ref, fw::fmt("*{}", iteratorVar(node)), innerSizeVar, out);
   } else if (layout.at(ref).kind == IRLayout::Kind::ChainList) {
      if (chainSumCached(program, res, layout, ref))
         out << fw::fmt("{} *= {};", innerSizeVar, cachedChainListTuples(program, chainBuild(program, layout, ref), fw::fmt("{}", currentList), node.legacyId)) << fw::endl();
      else
         emitChainListTupleCount(program, chainBuild(program, layout, ref), currentList, innerSizeVar, node.legacyId, out);
   } else if (node.isLeaf()) {
      out << fw::fmt("{} *= {}.size();", innerSizeVar, currentList) << fw::endl();
   } else {
      const FWContainer loopVar = fw::fmt("iterSize{}", node.legacyId);
      const FWContainer sumVar = fw::fmt("sum{}", node.legacyId);
      const FWContainer localSizeVar = fw::fmt("size{}", node.legacyId);
      const bool memo = sharedElementCaches(program, iter, layout, ref);
      out << fw::fmt("size_t {} = 0;", sumVar) << fw::endl()
          << fw::fmt("for (auto& {} : {}) {{", loopVar, currentList) << fw::endl();
      if (memo)
         out << fw::fmt("  size_t {} = std::atomic_ref(std::get<0>({})).load(std::memory_order_relaxed);", localSizeVar, loopVar) << fw::endl()
             << fw::fmt("  if ({} == 0) {{", localSizeVar) << fw::endl()
             << fw::fmt("  {} = 1;", localSizeVar) << fw::endl();
      else
         out << fw::fmt("  size_t {} = 1;", localSizeVar) << fw::endl();
      for (NodeRef child : node.children) {
         FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, ref, child), loopVar);
         emitIteratedTupleSizeBody(program, res, iter, layout, child, childList, localSizeVar, out);
      }
      if (memo)
         out << fw::fmt("  std::atomic_ref(std::get<0>({})).store({}, std::memory_order_relaxed);", loopVar, localSizeVar) << fw::endl()
             << "  }" << fw::endl();
      out << fw::fmt("  {} += {};", sumVar, localSizeVar) << fw::endl()
          << "}" << fw::endl()
          << fw::fmt("{} *= {};", innerSizeVar, sumVar) << fw::endl();
   }
   emitIteratedTupleSizeCacheClose(program, iter, layout, ref, sizeVar, out);
}
// ---------------------------------------------------------------------------------------------------
// A non-root node's contribution to iterableSize(): distinct positions, not tuples -- an unrequired leaf is a 0/1
// presence, and every required non-leaf node writes its count into its size slot (always, no useCache).
void emitIterableSizeChild(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& currentList, const FWContainer& previousSizeVar, FileWriter& out) {
   const IRNode& node = program[ref];
   const bool required = hasOwnPosition(program, iter, layout, ref);

   // LAZY: an unrequired ChainList is a 0/1 presence like a leaf; a required one counts its entries, each
   // weighted by the positions of the children this iterator owns below it.
   if (layout.at(ref).kind == IRLayout::Kind::ChainList) {
      if (!required) {
         out << fw::fmt("{} *= !{}.empty(); // node{} not required, check if empty", previousSizeVar, currentList, node.legacyId) << fw::endl();
         return;
      }
      if (ownedChainChildren(program, iter, layout, ref).empty()) {
         out << fw::fmt("{} *= {}.size();", previousSizeVar, currentList) << fw::endl();
         return;
      }
      // Each entry contributes the positions of the children this iterator owns below it.
      const std::string entry = "chainEntry" + std::to_string(node.legacyId);
      out << fw::fmt("{{ size_t chainPositions{} = 0;", node.legacyId) << fw::endl()
          << fw::fmt("for (const auto& {} : {}) chainPositions{} += {};", entry, currentList, node.legacyId, entryPositions(program, iter, layout, ref, entry)) << fw::endl()
          << fw::fmt("{} *= chainPositions{}; }}", previousSizeVar, node.legacyId) << fw::endl();
      return;
   }
   if (!required && node.isLeaf()) {
      out << fw::fmt("{} *= !{}.empty(); // node{} not required, check if empty", previousSizeVar, currentList, node.legacyId) << fw::endl();
      return;
   }
   if (required && node.isLeaf()) {
      out << fw::fmt("{} *= {}.size();", previousSizeVar, currentList) << fw::endl();
      return;
   }

   const FWContainer loopVar = fw::fmt("iterSize{}", node.legacyId);
   const FWContainer sizeVar = fw::fmt("size{}", node.legacyId);
   const FWContainer sumVar = fw::fmt("sum{}", node.legacyId);
   out << fw::fmt("size_t {} = 0;", sumVar) << fw::endl()
       << fw::fmt("for (auto& {} : {}) {{", loopVar, currentList) << fw::endl()
       << fw::fmt("  size_t {} = 1;", sizeVar) << fw::endl();
   for (NodeRef child : node.children) {
      FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, ref, child), loopVar);
      emitIterableSizeChild(program, iter, layout, child, childList, sizeVar, out);
   }
   if (required)
      out << fw::fmt("  std::get<0>({}) = {};", loopVar, sizeVar) << fw::endl();
   out << fw::fmt("  {} += {};", sumVar, sizeVar) << fw::endl();
   if (!required)
      out << fw::fmt("  if ({} != 0) break;  // only check for non empty children, nodes are not required", sumVar) << fw::endl();
   out << "}" << fw::endl();

   if (required)
      out << fw::fmt("{} *= {};", previousSizeVar, sumVar) << fw::endl();
   else
      out << fw::fmt("{} *= std::min<size_t>({}, 1);", previousSizeVar, sumVar) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Positions the children the current entry of `chain` owns at the rest index `chainRest<chain>`: a mixed-radix counter,
// last child fastest; an inner ChainList with owned children walks its entries by their weight first.
void emitOwnedChainPositioning(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef chain, FileWriter& out) {
   const uint32_t id = program[chain].legacyId;
   const std::vector<NodeRef> owned = ownedChainChildren(program, iter, layout, chain);
   for (auto it = owned.rbegin(); it != owned.rend(); ++it) {
      const IRNode& child = program[*it];
      const FWContainer list = ownedChildList(program, iter, layout, chain, *it, fw::fmt("*i.{}", iteratorVar(program[chain])));
      if (!hasWeightedPositions(program, iter, layout, *it)) {
         out << fw::fmt("i.{} = {}.begin();", iteratorVar(child), list) << fw::endl()
             << fw::fmt("for (size_t k = chainRest{} % {}.size(); k != 0; --k) ++i.{};", id, list, iteratorVar(child)) << fw::endl()
             << fw::fmt("chainRest{} /= {}.size();", id, list) << fw::endl();
         continue;
      }
      out << fw::fmt("const size_t positions{} = {};", child.legacyId, listPositions(program, iter, layout, *it, fw::fmt("{}", list))) << fw::endl()
          << fw::fmt("size_t chainRest{0} = chainRest{1} % positions{0};", child.legacyId, id) << fw::endl()
          << fw::fmt("chainRest{} /= positions{};", id, child.legacyId) << fw::endl()
          << fw::fmt("i.{} = {}.begin();", iteratorVar(child), list) << fw::endl()
          << fw::fmt("for (size_t w = {1}; chainRest{0} >= w; w = {1}) {{", child.legacyId, entryPositions(program, iter, layout, *it, "*i.iter" + std::to_string(child.legacyId))) << fw::endl()
          << fw::fmt("  chainRest{} -= w;", child.legacyId) << fw::endl()
          << fw::fmt("  ++i.{};", iteratorVar(child)) << fw::endl()
          << "}" << fw::endl();
      emitOwnedChainPositioning(program, iter, layout, *it, out);
   }
}
// ---------------------------------------------------------------------------------------------------
// One required node of beginAt. `previousTotalSize` holds the positions the parent's current element spans; divided by
// this node's list positions (not for an only child) it is the number of positions one position of this node's subtree
// stands for (`sizeScaler`). Returns the offset a following sibling starts from.
FWContainer emitBeginAtBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef ref, const FWContainer& currentList, const FWContainer& previousOffset, const FWContainer& initialShift, const FWContainer& previousTotalSize, NodeRef parent, FileWriter& out) {
   const IRNode& node = program[ref];
   // LAZY: a required ChainList's positions are its entries, weighted by the positions of its owned children.
   const bool chain = layout.at(ref).kind == IRLayout::Kind::ChainList;
   const bool leafLike = node.isLeaf() || chain;
   const std::vector<NodeRef> owned = chain ? ownedChainChildren(program, iter, layout, ref) : std::vector<NodeRef>{};
   out << fw::fmt("size_t offset{} = {};", node.legacyId, previousOffset) << fw::endl()
       << "{" << fw::endl();

   if (!previousTotalSize.isNOP()) {
      if (program[parent].children.size() == 1) {
         // nothing to do -- parent's scaler already applies to its one and only child unchanged
      } else if (leafLike && owned.empty()) {
         out << fw::fmt("{} /= {}.size();", previousTotalSize, currentList) << fw::endl();
      } else if (chain) {
         const std::string entry = "chainEntry" + std::to_string(node.legacyId);
         out << fw::fmt("size_t listSize{} = 0;", node.legacyId) << fw::endl()
             << fw::fmt("for (const auto& {} : {}) listSize{} += {};", entry, currentList, node.legacyId, entryPositions(program, iter, layout, ref, entry)) << fw::endl()
             << fw::fmt("{} /= listSize{};", previousTotalSize, node.legacyId) << fw::endl();
      } else {
         out << fw::fmt("size_t listSize{} = 0;", node.legacyId) << fw::endl()
             << fw::fmt("for (auto iter = {}.begin(); !iter.isLast(); ++iter) {{", currentList) << fw::endl()
             << fw::fmt("  listSize{} += std::get<0>(*iter);", node.legacyId) << fw::endl()
             << "}" << fw::endl()
             << fw::fmt("{} /= listSize{};", previousTotalSize, node.legacyId) << fw::endl();
      }
      out << fw::endl();
   }

   const FWContainer element = fw::fmt("*i.{}", iteratorVar(node));
   const FWContainer tupleSize = chain ? entryPositions(program, iter, layout, ref, "*i.iter" + std::to_string(node.legacyId)) : leafLike ? fw::fmt("1") :
                                                                                                                                            fw::fmt("std::get<0>({})", element);
   const FWContainer sizeScaler = previousTotalSize.isNOP() ? fw::fmt("1") : fw::fmt("{}", previousTotalSize);

   out << fw::fmt("i.{} = {}.begin();", iteratorVar(node), currentList) << fw::endl()
       << fw::condition(!initialShift.isNOP(), fw::fmt("i.{} += {};", iteratorVar(node), initialShift)) << fw::endl_non_empty()
       << fw::fmt("const size_t sizeScaler{} = {};", node.legacyId, sizeScaler) << fw::endl()
       << fw::fmt("while (offset{0} + sizeScaler{0} * {1} <= idx) {{", node.legacyId, tupleSize) << fw::endl()
       << fw::fmt("  offset{0} += sizeScaler{0} * {1};", node.legacyId, tupleSize) << fw::endl()
       << fw::fmt("  ++i.{};", iteratorVar(node)) << fw::endl()
       << "  assert(!i.isLast());" << fw::endl()
       << "}" << fw::endl();
   // Inside the entry the owned children are a mixed-radix counter; `offset` counts what they consume, so the next
   // sibling starts from the right rest.
   if (!owned.empty()) {
      out << fw::fmt("size_t chainRest{0} = (idx - offset{0}) / sizeScaler{0};", node.legacyId) << fw::endl()
          << fw::fmt("offset{0} += chainRest{0} * sizeScaler{0};", node.legacyId) << fw::endl();
      emitOwnedChainPositioning(program, iter, layout, ref, out);
   }
   out << "}" << fw::endl();

   if (node.children.size() == 1 || chain)
      out << fw::fmt("[[maybe_unused]] size_t tupleSize{} = {};", node.legacyId, sizeScaler) << fw::endl();
   else
      out << fw::fmt("[[maybe_unused]] size_t tupleSize{} = std::get<0>({}) * {};", node.legacyId, element, sizeScaler) << fw::endl();

   const FWContainer nextTotalSize = fw::fmt("tupleSize{}", node.legacyId);
   // Siblings are consecutive in beginAt's flat order: each starts from the offset the previous one's whole subtree
   // reached (the recursion's return value), not from this node's.
   FWContainer currentOffset = fw::fmt("offset{}", node.legacyId);
   for (NodeRef child : node.children) {
      if (!chain && hasOwnPosition(program, iter, layout, child)) {
         FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, ref, child), element);
         currentOffset = emitBeginAtBody(program, iter, layout, child, childList, currentOffset, fw::nop(), nextTotalSize, ref, out);
      }
   }
   return currentOffset;
}
// ---------------------------------------------------------------------------------------------------
// The nodes genAppendHandleStorage declares a `handle<N>` for: its walk, stopping at a node the lower half owns or a
// Reference node. Naming hs.handle<N> for any other node does not compile.
void collectHandleStorageNodes(const IRProgram& program, const IRTree& tree, NodeRef ref, std::unordered_set<NodeRef>& result) {
   if (program.translate(ref, tree.lowerTree).valid())
      return;
   if (program[ref].kind == IRNode::Kind::Reference)
      return;
   result.insert(ref);
   for (NodeRef child : program[ref].children)
      collectHandleStorageNodes(program, tree, child, result);
}
// ---------------------------------------------------------------------------------------------------
// fromHandleStorage's body: a required node takes its cursor from `hs.handle<N>` where declared, else begins from its
// parent. Stops at a Reference node: its children are the referenced tree's.
void emitFromHandleStorageBody(const IRProgram& program, IterRef iter, const LayoutMap& layout, const std::unordered_set<NodeRef>& handleStorageNodes, NodeRef ref, const FWContainer& currentList, FileWriter& out) {
   const IRNode& node = program[ref];
   const bool own = ref == program[iter.owner()].root || hasOwnPosition(program, iter, layout, ref);
   if (own && handleStorageNodes.contains(ref))
      out << fw::fmt("i.{} = hs.handle{};", iteratorVar(node), node.legacyId) << fw::endl();
   else if (own && !currentList.isNOP())
      out << fw::fmt("i.{} = {}.begin();", iteratorVar(node), currentList) << fw::endl();
   if (node.kind == IRNode::Kind::Reference)
      return;
   for (NodeRef child : node.children) {
      if (reachesOwnPosition(program, iter, layout, child)) {
         FWContainer childList = childListOf(program, iter, layout, ref, child, "i.");
         emitFromHandleStorageBody(program, iter, layout, handleStorageNodes, child, childList, out);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIteratorVars(const IRProgram& program, IterRef iter, const LayoutMap& layout, FWContainer prefix, FileWriter& out,
                                  std::optional<uint32_t> handleStorageTree) {
   const IRTree& tree = program[iter.owner()];
   emitVar(program, iter, layout, tree.root, true, prefix, handleStorageTree, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genConstructor(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   // A referencing iterator gets its state from fromReferencedIterator instead -- it never owns a handle
   // of its own to construct from.
   if (program[iter].referenced.valid())
      return;
   const IRTree& tree = program[iter.owner()];
   const IRNode& root = program[tree.root];

   out << fw::pushSeparator(",", true, false)
       << fw::fmt("{}({}::Iterator&& handle, [[maybe_unused]] {}& fti)", iteratorTemplateName(program[iter]), listTypeName(root), treeName(tree)) << fw::endl()
       << fw::fmt(" : {}(std::move(handle))", iteratorVar(root)) << fw::endl();
   emitConstructorBody(program, iter, layout, tree.root, false, fw::nop(), out);
   out << "{" << fw::endl()
       << "  assert(!isAnyLast());" << fw::endl()
       << "}" << fw::endl();

   out << fw::fmt("{0}(const {0}& other)", iteratorTemplateName(program[iter])) << fw::endl()
       << fw::fmt(" : {0}(other.{0})", iteratorVar(root));
   emitConstructorBody(program, iter, layout, tree.root, true, fw::nop(), out);
   out << " {" << fw::endl()
       << "  assert(!isAnyLast());" << fw::endl()
       << "}" << fw::endl()
       << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// The other instance's iterator converted to this one (FactorizedIterator<N> -> PinnedIterator<N>), as a hashtable
// insert does. Every cursor member is copied; one left out would silently stay empty. Explicit: an implicit conversion
// would create a temporary, and a FixedCursor's pointer to it would dangle.
void genPinnedConversion(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   const IRNode& root = program[tree.root];
   out << fw::pushSeparator(",", true, false)
       << "template <bool OtherPinned>" << fw::endl()
       << "   requires(OtherPinned != Pinned)" << fw::endl()
       << fw::fmt("explicit {0}(const {0}<OtherPinned>& other)", iteratorTemplateName(program[iter])) << fw::endl()
       << fw::fmt(" : {0}(other.{0})", iteratorVar(root));
   emitConstructorBody(program, iter, layout, tree.root, true, fw::nop(), out);
   out << " {}" << fw::endl()
       << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genFromReferencedIterator(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRIterator& it = program[iter];
   if (!it.referenced.valid())
      return;
   const IRTree& tree = program[iter.owner()];
   const IRNode& root = program[tree.root];
   const IRIterator& referenced = program[it.referenced];

   out << fw::fmt("static {} fromReferencedIterator(const {}& r) {{", iteratorTemplateName(it), iteratorName(referenced)) << fw::endl()
       << fw::fmt("{} i;", iteratorTemplateName(it)) << fw::endl()
       << fw::fmt("i.{0} = r.get{0}();", iteratorVar(root)) << fw::endl();
   emitFromReferencedIteratorBody(program, iter, layout, tree.root, true, fw::nop(), out);
   out << "if (i.isAnyLast()) ++i;" << fw::endl()
       << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genFromHandleStorage(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   // A referencing iterator never owns a handle of its own (as in genConstructor/genBegin).
   if (program[iter].referenced.valid())
      return;
   const IRTree& tree = program[iter.owner()];
   if (!hasOwnPosition(program, iter, layout, tree.root))
      return;
   // HandleStorage exists only on a merged tree (genAppendHandleStorage).
   if (!tree.wasMerged)
      return;

   std::unordered_set<NodeRef> handleStorageNodes;
   collectHandleStorageNodes(program, tree, tree.root, handleStorageNodes);

   out << fw::fmt("static {} fromHandleStorage(const HandleStorage& hs) {{", iteratorTemplateName(program[iter])) << fw::endl()
       << fw::fmt("{} i;", iteratorTemplateName(program[iter])) << fw::endl();
   emitFromHandleStorageBody(program, iter, layout, handleStorageNodes, tree.root, fw::nop(), out);
   out << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genBegin(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   // Mirrors genConstructor: a referencing iterator is never begin()'d directly, only ever produced via
   // fromReferencedIterator.
   if (program[iter].referenced.valid())
      return;
   const IRTree& tree = program[iter.owner()];

   out << fw::fmt("static {} begin({}& t, size_t offset=0) {{", iteratorTemplateName(program[iter]), treeName(tree)) << fw::endl()
       << fw::fmt("{} i;", iteratorTemplateName(program[iter])) << fw::endl();
   emitBeginBody(program, iter, layout, tree.root, true, "t.cl", out);
   out << "if (i.isAnyLast()) ++i;" << fw::endl()
       << "return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIsLast(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];

   out << "bool isLast() const { return true" << fw::pushSeparator(" && ", false, false);
   emitIsLastBody(program, iter, layout, tree.root, out);
   out << "; }" << fw::endl() << fw::popSeparator();

   out << "bool isAnyLast() const { return false" << fw::pushSeparator(" || ", false, false);
   emitIsLastBody(program, iter, layout, tree.root, out);
   out << "; }" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genGetIteratorVariable(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   emitGetIteratorVariableBody(program, iter, layout, tree.root, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIncrement(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];

   std::vector<NodeRef> contained;
   collectContainedNodes(program, iter, layout, tree.root, contained);
   std::vector<NodeRef> variable;
   collectVariableNodes(program, iter, layout, tree.root, variable);

   out << fw::fmt("{0}& operator++() {{ size_t v = 0; return increment(v); }}", iteratorTemplateName(program[iter])) << fw::endl()
       << fw::fmt("{}& increment([[maybe_unused]] size_t& rootIncs) {{", iteratorTemplateName(program[iter])) << fw::endl();

   if (variable.empty()) {
      // Every position is fixed by the iterator this one references: nothing of its own to step.
      for (NodeRef f : contained)
         out << fw::fmt("{}.setEnd();", iteratorVar(program[f])) << fw::endl();
      out << "assert(isLast());" << fw::endl();
   } else {
      emitIncrementStep(program, iter, layout, variable, variable.size() - 1, contained, out);
   }
   out << "return *this;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genEquality(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   const auto genOne = [&](const char* op, const char* separator, const char* neutral) {
      out << fw::fmt("bool operator{}([[maybe_unused]] const {}& other) const {{ return {}", op, iteratorTemplateName(program[iter]), neutral)
          << fw::pushSeparator(separator, false, false);
      emitEqualityBody(program, iter, layout, tree.root, op, out);
      out << "; }" << fw::endl() << fw::popSeparator();
   };
   genOne("==", " && ", "true");
   genOne("!=", " || ", "false");
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIsOtherRoot(const IRProgram& program, IterRef iter, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   if (!isNodeRequiredByReferenceIterator(program, iter, tree.root))
      return;
   out << fw::fmt("bool isOtherRoot(const {0}& other) {{ return {1} != other.{1}; }}", iteratorTemplateName(program[iter]), iteratorVar(program[tree.root])) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIsSubtreeEmpty(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   out << "bool isSubtreeEmpty() const { return false" << fw::pushSeparator(" || ", false, false);
   emitIsSubtreeEmptyBody(program, iter, layout, tree.root, out);
   out << "; }" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genClearCachedIteratedTupleSize(const IRProgram& program, IterRef iter, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[iter.owner()];
   const IRNode& root = program[tree.root];
   out << fw::fmt("static void clearCachedIteratedTupleSize([[maybe_unused]] {}& fti) {{", treeName(tree)) << fw::endl();
   if (!SettingBase::getSetting<bool>("codegen.cacheCountStar")->get()) {
      out << "}" << fw::endl();
      return;
   }
   const bool parallel = SettingBase::getSetting<bool>("codegen.parallelFor")->get();
   const bool usePool = SettingBase::getSetting<bool>("codegen.threadPool")->get();
   const FWContainer currentList = "fti.cl";

   if (parallel) {
      const size_t chunkSize = SettingBase::getSetting<size_t>("codegen.chunkSize")->get();
      if (usePool)
         out << fw::fmt("ThreadPool::getPool().parallelFor(BlockedRange(0, {}.size(), {}), [&](BlockedRange range) {{", currentList, chunkSize) << fw::endl();
      else
         out << fw::fmt("tbb::parallel_for(tbb::blocked_range<size_t>(0, {}.size(), {}), [&](tbb::blocked_range<size_t> range) {{", currentList, chunkSize) << fw::endl();
      out << "  size_t idx = range.begin();" << fw::endl()
          << fw::fmt("  for (auto iterClear{0} = {1}.begin() + idx; idx != range.end(); ++iterClear{0}, ++idx) {{", root.legacyId, currentList) << fw::endl();
   } else {
      out << fw::fmt("for (auto iterClear{0} = {1}.begin(); !iterClear{0}.isLast(); ++iterClear{0}) {{", root.legacyId, currentList) << fw::endl();
   }
   out << fw::fmt("std::get<0>(*iterClear{}) = 0;", root.legacyId) << fw::endl();
   for (NodeRef child : root.children) {
      if (!hasOwnPosition(program, iter, layout, child))
         continue;
      FWContainer childList = fw::fmt("std::get<{}>(*iterClear{})", childSlot(program, layout, tree.root, child), root.legacyId);
      emitClearCachedTupleSizeBody(program, iter, layout, child, childList, out);
   }
   out << "  }" << fw::endl()
       << fw::condition(parallel, "});") << fw::endl_non_empty()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// The root's loop also builds `bounds`, per-50-row cumulative counts genBeginAt searches, so it is handled here and not
// by emitIterableSizeChild. The root is always handled as required and is never a leaf (single-node trees are emitted
// elsewhere).
void factDB::gen::genIterableSize(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, FileWriter& out) {
   // None for a referencing iterator, as in genConstructor/genBegin.
   if (program[iterRef].referenced.valid())
      return;
   const IRTree& tree = program[iterRef.owner()];
   const NodeRef rootRef = tree.root;
   const IRNode& root = program[rootRef];
   const bool parallel = SettingBase::getSetting<bool>("codegen.parallelFor")->get();

   out << fw::fmt("static std::pair<size_t, std::vector<size_t>> iterableSize({}& tbl) {{", treeName(tree)) << fw::endl()
       << "  // returns the number of different values this iterator can take." << fw::endl()
       << fw::fmt("  {} totalSize = {};", parallel ? "std::atomic<size_t>" : "size_t", parallel ? "0" : "1") << fw::endl()
       << "  std::vector<size_t> bounds;" << fw::endl()
       << "  bounds.resize(tbl.cl.size()/50 + 1);" << fw::endl()
       << fw::endl();

   const FWContainer loopVar = fw::fmt("iterSize{}", root.legacyId);
   const FWContainer sizeVar = fw::fmt("size{}", root.legacyId);
   const FWContainer sumVar = fw::fmt("sum{}", root.legacyId);

   if (parallel) {
      const bool usePool = SettingBase::getSetting<bool>("codegen.threadPool")->get();
      const bool tlsBase = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
      const size_t chunkSize = SettingBase::getSetting<size_t>("codegen.chunkSize")->get();
      if (usePool)
         out << fw::fmt("ThreadPool::getPool().parallelFor(factDB::BlockedRange(0, tbl.cl.size(), {}), [&](factDB::BlockedRange range) {{", chunkSize) << fw::endl();
      else
         out << fw::fmt("tbb::parallel_for(tbb::blocked_range<size_t>(0, tbl.cl.size(), {}), [&](tbb::blocked_range<size_t> range) {{", chunkSize) << fw::endl();
      out << fw::fmt("  size_t {} = 0;", sumVar) << fw::endl()
          << fw::fmt("  size_t idx{} = range.begin();", root.legacyId) << fw::endl();
      if (tlsBase) {
         out << fw::fmt("  auto {}Iter = tbl.cl.begin() + idx{};", loopVar, root.legacyId) << fw::endl()
             << fw::fmt("  for (; idx{0} != range.end(); ++idx{0}, ++{1}Iter) {{", root.legacyId, loopVar) << fw::endl()
             << fw::fmt("    auto& {0} = *{0}Iter;", loopVar) << fw::endl();
      } else {
         out << fw::fmt("  for (; idx{0} != range.end(); ++idx{0}) {{", root.legacyId) << fw::endl()
             << fw::fmt("    auto& {} = tbl.cl[idx{}];", loopVar, root.legacyId) << fw::endl();
      }
      out << fw::fmt("    size_t {} = 1;", sizeVar) << fw::endl();
      for (NodeRef child : root.children) {
         FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, rootRef, child), loopVar);
         emitIterableSizeChild(program, iterRef, layout, child, childList, sizeVar, out);
      }
      out << fw::fmt("    if (idx{0} != 0 && idx{0} % 50 == 0) {{", root.legacyId) << fw::endl()
          << fw::fmt("      std::atomic_ref(bounds[(idx{0}-1)/50]) += {1};", root.legacyId, sumVar) << fw::endl()
          << fw::fmt("      totalSize += {};", sumVar) << fw::endl()
          << fw::fmt("      {} = 0;", sumVar) << fw::endl()
          << "    }" << fw::endl()
          << fw::fmt("    std::get<0>({}) = {};", loopVar, sizeVar) << fw::endl()
          << fw::fmt("    {} += {};", sumVar, sizeVar) << fw::endl()
          << "  }" << fw::endl()
          << fw::fmt("  if (idx{0} != 0) std::atomic_ref(bounds[(idx{0}-1)/50]) += {1};", root.legacyId, sumVar) << fw::endl()
          << fw::fmt("  totalSize += {};", sumVar) << fw::endl()
          << "});" << fw::endl()
          << "for (size_t runningSum = 0; auto& b : bounds) {" << fw::endl()
          << "  runningSum += b;" << fw::endl()
          << "  b = runningSum;" << fw::endl()
          << "}" << fw::endl();
   } else {
      out << fw::fmt("size_t {} = 0;", sumVar) << fw::endl()
          << "size_t clIdx = 0;" << fw::endl()
          << fw::fmt("for (auto& {} : tbl.cl) {{", loopVar) << fw::endl()
          << fw::fmt("  size_t {} = 1;", sizeVar) << fw::endl();
      for (NodeRef child : root.children) {
         FWContainer childList = fw::fmt("std::get<{}>({})", childSlot(program, layout, rootRef, child), loopVar);
         emitIterableSizeChild(program, iterRef, layout, child, childList, sizeVar, out);
      }
      out << "  if (clIdx != 0 && clIdx % 50 == 0) {" << fw::endl()
          << fw::fmt("    bounds[(clIdx-1) / 50] = {};", sumVar) << fw::endl()
          << "  }" << fw::endl()
          << "  ++clIdx;" << fw::endl()
          << fw::fmt("  std::get<0>({}) = {};", loopVar, sizeVar) << fw::endl()
          << fw::fmt("  {} += {};", sumVar, sizeVar) << fw::endl()
          << "}" << fw::endl()
          << fw::fmt("totalSize *= {};", sumVar) << fw::endl()
          << "bounds.back() = totalSize;" << fw::endl();
   }
   out << "  return {totalSize, bounds};" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genBeginAt(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, FileWriter& out) {
   // As in genConstructor/genBegin: none for a referencing iterator.
   if (program[iterRef].referenced.valid())
      return;
   const IRTree& tree = program[iterRef.owner()];

   out << fw::fmt("static {} beginAt({}& t, size_t idx, const std::vector<size_t>& bounds) {{", iteratorTemplateName(program[iterRef]), treeName(tree)) << fw::endl()
       << "  auto lowerBound = std::lower_bound(bounds.begin(), bounds.end(), idx);" << fw::endl()
       << "  assert(lowerBound != bounds.end());" << fw::endl()
       << "  auto idxOffset = (lowerBound - bounds.begin()) * 50;" << fw::endl()
       << fw::fmt("  {} i;", iteratorTemplateName(program[iterRef])) << fw::endl();

   emitBeginAtBody(program, iterRef, layout, tree.root, "t.cl", "(idxOffset == 0 ? 0 : *(lowerBound-1))", "idxOffset", fw::nop(), NodeRef{}, out);

   out << "  return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIteratedTupleSize(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, const IRResolution& res, FileWriter& out) {
   const IRIterator& iter = program[iterRef];
   const IRTree& tree = program[iterRef.owner()];
   const NodeRef rootRef = tree.root;
   const IRNode& root = program[rootRef];

   // The root is looped over when nothing pins it: nothing is required, or a referencing iterator whose chain and
   // itself do not require it.
   const bool iterateFirst = (iter.referenced.valid() && !isNodeRequiredByReferenceIterator(program, iterRef, rootRef) && !hasOwnPosition(program, iterRef, layout, rootRef)) ||
      iter.required.empty();

   out << "size_t iteratedTupleSize([[maybe_unused]] bool useCache=true) const {" << fw::endl()
       << "size_t totalSize = 0;" << fw::endl();
   if (!iterateFirst) {
      out << fw::fmt("size_t size{} = 1;", root.legacyId) << fw::endl();
      const FWContainer sizeVar = fw::fmt("size{}", root.legacyId);
      const FWContainer innerSizeVar = emitIteratedTupleSizeCacheOpen(program, iterRef, layout, rootRef, sizeVar, out);
      emitFixedNodeChildren(program, res, iterRef, layout, rootRef, fw::fmt("*{}", iteratorVar(root)), innerSizeVar, out);
      emitIteratedTupleSizeCacheClose(program, iterRef, layout, rootRef, sizeVar, out);
      out << fw::fmt("totalSize += size{};", root.legacyId) << fw::endl();
   } else {
      out << fw::fmt("for (auto iterSize{0} = {1}; !iterSize{0}.isLast(); ++iterSize{0}) {{", root.legacyId, iteratorVar(root)) << fw::endl()
          << fw::fmt("  size_t size{} = 1;", root.legacyId) << fw::endl();
      const FWContainer sizeVar = fw::fmt("size{}", root.legacyId);
      const FWContainer innerSizeVar = emitIteratedTupleSizeCacheOpen(program, iterRef, layout, rootRef, sizeVar, out);
      emitFixedNodeChildren(program, res, iterRef, layout, rootRef, fw::fmt("*iterSize{}", root.legacyId), innerSizeVar, out);
      emitIteratedTupleSizeCacheClose(program, iterRef, layout, rootRef, sizeVar, out);
      out << fw::fmt("  totalSize += size{};", root.legacyId) << fw::endl()
          << "}" << fw::endl();
   }
   out << "return totalSize;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
FWContainer factDB::gen::childListExpr(const IRProgram& program, IterRef iter, const LayoutMap& layout, NodeRef parent, NodeRef child, const char* prefix) {
   return childListOf(program, iter, layout, parent, child, prefix);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genReferenceTypedef(const IRProgram& program, IterRef iterRef, FileWriter& out) {
   const IRIterator& iter = program[iterRef];
   out << fw::fmt("using reference = std::tuple<{}>;",
                  fw::iter(iter.iteratedIUs | std::views::transform([](const IU* iu) { return fw::lc("const ", iu->type.toString()); })))
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// The `get<Attribute>()` overloads at and below the required ChainList `chainNode`: they forward to its current entry's
// stored iterator; a node this iterator owns there is read from its own position (a static_assert checks both sides
// name the same list type).
void emitChainEntryForwards(const IRProgram& program, IterRef iter, const LayoutMap& layout, const IRResolution& res, NodeRef chainNode, NodeRef ref, FileWriter& out) {
   const IRNode& node = program[ref];
   if (ref != chainNode && ownsBelowChain(program, iter, layout, ref) && layout.at(ref).kind == IRLayout::Kind::ChainList) {
      // An inner ChainList this iterator walks: its own current entry is what everything at and below it forwards to.
      const ChainPosition pos = chainPosition(program, iter, layout, ref);
      out << fw::fmt("static_assert(std::is_same_v<{}, {}::ListType{}>);", listTypeName(node), treeName(program[pos.build.owner()]), program[pos.inBuild].legacyId) << fw::endl();
      emitChainEntryForwards(program, iter, layout, res, ref, ref, out);
      return;
   }
   if (ref != chainNode && ownsBelowChain(program, iter, layout, ref)) {
      const ChainPosition pos = chainPosition(program, iter, layout, ref);
      // The element is the build side's, so are its slots.
      const auto& slots = res.layout(pos.build.owner()).at(pos.inBuild).slots;
      if (slots.ius.size() != node.ius.size())
         throw std::logic_error("dereference: node " + std::to_string(node.legacyId) + " below the ChainList of node " +
                                std::to_string(program[chainNode].legacyId) + " is owned by this iterator, but its counterpart " +
                                std::to_string(program[pos.inBuild].legacyId) + " in FactorizedTable" +
                                std::to_string(program[pos.build.owner()].legacyRootId) + " has no element slots (layout kind " +
                                std::to_string(static_cast<int>(res.layout(pos.build.owner()).at(pos.inBuild).kind)) + ", node kind " +
                                toString(program[pos.inBuild].kind) + "); owning a cursor there is not generated yet");
      out << fw::fmt("static_assert(std::is_same_v<{}, {}::ListType{}>);", listTypeName(node), treeName(program[pos.build.owner()]), program[pos.inBuild].legacyId) << fw::endl()
          << fw::pushSeparator("else ") << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(node)) << fw::endl();
      for (size_t i = 0; i != node.ius.size(); ++i)
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*{});", pbEnumMember(node, *node.ius[i]), slots.ius[i], iteratorVar(node)) << fw::endl();
      out << "}" << fw::endl() << fw::popSeparator();
      // Its children: one this iterator steps as well has accessors of its own (the same rule, one level down); any
      // other one is its whole list in the owned element, at the build side's slot.
      const auto& buildChildren = program[pos.inBuild].children;
      for (NodeRef child : node.children) {
         if (ownsBelowChain(program, iter, layout, child)) {
            emitChainEntryForwards(program, iter, layout, res, chainNode, child, out);
            continue;
         }
         const NodeRef childInBuild = program.translate(child, pos.build.owner());
         const auto it = std::find(buildChildren.begin(), buildChildren.end(), childInBuild);
         if (it == buildChildren.end() || static_cast<size_t>(it - buildChildren.begin()) >= slots.children.size())
            throw std::logic_error("dereference: child " + std::to_string(program[child].legacyId) + " of the owned node " + std::to_string(node.legacyId) +
                                   " has no slot in the build side's element");
         out << fw::fmt("template <{} Attribute> auto& get() const {{ return std::get<{}>(*{}); }}", pbEnum(program[child]),
                        slots.children[static_cast<size_t>(it - buildChildren.begin())], iteratorVar(node))
             << fw::endl();
      }
      return;
   }
   out << fw::fmt("template <{} Attribute> auto& get() const {{ return {}.template get<Attribute>(); }}", pbEnum(node),
                  chainEntryIterator(program, chainBuild(program, layout, chainNode), fw::fmt("*{}", iteratorVar(program[chainNode]))))
       << fw::endl();
   for (NodeRef child : node.children)
      emitChainEntryForwards(program, iter, layout, res, chainNode, child, out);
}
// ---------------------------------------------------------------------------------------------------
// One required node's `get<Attribute>()` overloads: its own IUs from `*iter<N>`, then per child its own block if it is
// required, else its unbegun list.
void emitDereferenceAllAccessibleBody(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, const IRResolution& res, NodeRef ref, FileWriter& out) {
   const IRNode& node = program[ref];
   if (layout.at(ref).kind == IRLayout::Kind::ChainList) {
      emitChainEntryForwards(program, iterRef, layout, res, ref, ref, out);
      return;
   }
   const auto& slots = layout.at(ref).slots;

   out << fw::pushSeparator("else ")
       << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(node)) << fw::endl();
   for (size_t i = 0; i != node.ius.size(); ++i)
      out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*{});", pbEnumMember(node, *node.ius[i]), slots.ius[i], iteratorVar(node)) << fw::endl();
   out << "}" << fw::endl() << fw::popSeparator();

   for (NodeRef child : node.children) {
      if (hasOwnPosition(program, iterRef, layout, child)) {
         emitDereferenceAllAccessibleBody(program, iterRef, layout, res, child, out);
      } else {
         out << fw::fmt("template <{} Attribute> auto& get() const {{ return std::get<{}>(*{}); }}",
                        pbEnum(program[child]), childSlot(program, layout, ref, child), iteratorVar(node))
             << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genDereferenceAllAccessible(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, const IRResolution& res, FileWriter& out) {
   const IRTree& tree = program[iterRef.owner()];
   emitDereferenceAllAccessibleBody(program, iterRef, layout, res, tree.root, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genDereference(const IRProgram& program, IterRef iterRef, FileWriter& out) {
   const IRTree& tree = program[iterRef.owner()];
   const IRIterator& iter = program[iterRef];

   out << "reference operator*() const {" << fw::endl()
       << "assert(!isAnyLast());" << fw::endl();
   for (const IU* iu : iter.iteratedIUs)
      out << fw::fmt("auto {0} = get<{1}::{0}>();", iu, treeName(tree)) << fw::endl();
   out << fw::fmt("return {{ {} }};", fw::iter(iter.iteratedIUs)) << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// A referencing iterator's signature names the referenced struct, which must be complete by then: emit referenced
// iterators first, each once.
void emitIteratorStruct(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, const IRResolution& res, std::unordered_set<uint32_t>& generated, HTVMode mode, FileWriter& out) {
   const IRIterator& iter = program[iterRef];
   if (iter.referenced.valid())
      emitIteratorStruct(program, iter.referenced, layout, res, generated, mode, out);
   if (!generated.insert(iterRef.idx).second)
      return;

   assert(hasPinnedIterators(program, program[iterRef.owner()]) && "emitIteratorStruct: a real tree's iterator");
   out << "template <bool Pinned>" << fw::endl()
       << fw::fmt("struct {} {{", iteratorTemplateName(iter)) << fw::endl()
       << "// iterated IUs: " << fw::pushSeparator(", ") << fw::iter(iter.iteratedIUs) << fw::popSeparator() << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   printIteratorGraphviz(program, iterRef, out);
   out << "*/" << fw::verbosity(true) << fw::endl();
   genReferenceTypedef(program, iterRef, out);
   genIteratorVars(program, iterRef, layout, fw::nop(), out);
   out << fw::fmt("{}() = default;", iteratorTemplateName(iter)) << fw::endl();
   genConstructor(program, iterRef, layout, out);
   genPinnedConversion(program, iterRef, layout, out);
   genFromReferencedIterator(program, iterRef, layout, out);
   genFromHandleStorage(program, iterRef, layout, out);
   genBegin(program, iterRef, layout, out);
   genBeginAt(program, iterRef, layout, out);
   genGetIteratorVariable(program, iterRef, layout, out);
   genIsLast(program, iterRef, layout, out);
   genIsSubtreeEmpty(program, iterRef, layout, out);
   genIsOtherRoot(program, iterRef, out);
   genClearCachedIteratedTupleSize(program, iterRef, layout, out);
   genIteratedTupleSize(program, iterRef, layout, res, out);
   genIterableSize(program, iterRef, layout, out);
   genEquality(program, iterRef, layout, out);
   genIncrement(program, iterRef, layout, out);
   genDereferenceAllAccessible(program, iterRef, layout, res, out);
   genDereference(program, iterRef, out);
   // After the accessors: the cursors call their deduced-return members, which must be processed first.
   genCursors(program, iterRef, layout, res, out);
   if (*notGeneratedIteratorMembers != '\0')
      out << fw::fmt("// not generated yet: {}", notGeneratedIteratorMembers) << fw::endl();
   out << "};" << fw::endl()
       << fw::fmt("using {} = {}<false>;", iteratorName(iter), iteratorTemplateName(iter)) << fw::endl()
       << fw::fmt("using PinnedIterator{} = {}<true>;", iter.legacyId, iteratorTemplateName(iter)) << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genIteratorStruct(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, const IRResolution& res, HTVMode mode, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   std::unordered_set<uint32_t> generated;
   for (const IRIterator& iter : tree.iterators) {
      emitIteratorStruct(program, iter.self, layout, res, generated, mode, out);
      // The tree-level `t.begin<N>(offset)` the pipeline calls (e.g. in a parallel hash build) forwards to the
      // iterator's static begin; none for a referencing iterator.
      if (!program[iter.self].referenced.valid())
         out << fw::fmt("{0} begin{1}(size_t offset=0) {{ return {0}::begin(*this, offset); }}", iteratorName(iter), iter.legacyId) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
