#include "factDB/newftree/gen/GenViewCursor.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/newftree/ir/ResolveViewCursors.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// ForwardWhole: `struct Iterate<N> : FixedCursor<FactorizedIterator<K>>` forwarding to its half. A bare
// `template <auto Attribute> get()` suffices: view cursors have no per-child accessors to collide with.
void emitForwardWhole(const IRProgram& program, const IRIterator& iter, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   const FWContainer half = program[cursor.owner.owner()].half(cursor.isUpperTree).member();
   out << fw::fmt("struct Iterate{} : FixedCursor<{}> {{", node.legacyId, iteratorName(iter)) << fw::endl()
       << "using FixedCursor::FixedCursor;" << fw::endl()
       << fw::fmt("auto& refCursor() const {{ return this->iter->{}; }}", half) << fw::endl()
       << "decltype(auto) element() const { return *refCursor(); }" << fw::endl()
       << fw::fmt("template <auto Attribute> decltype(auto) get() const {{ return this->iter->{}.template get<Attribute>(); }}", half) << fw::endl()
       << fw::fmt("static void checkConcept() {{ static_assert(NodeCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl();
   if (cursor.parent.valid())
      out << fw::fmt("auto begin{}() const {{ return Iterate{}(*this); }}", node.legacyId, node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// LowerRoot: the lower tree's root, a FixedCursor stepped by a sentinel -- `operator++` nulls the base's `iter`,
// `isLast()` tests it.
void emitLowerRoot(const IRProgram& program, const IRIterator& iter, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   out << fw::fmt("struct Iterate{} : FixedCursor<{}> {{", node.legacyId, iteratorName(iter)) << fw::endl()
       << "using FixedCursor::FixedCursor;" << fw::endl()
       << "auto& refCursor() const { return this->iter->lower; }" << fw::endl()
       << "decltype(auto) element() const { return *refCursor(); }" << fw::endl()
       << "template <auto Attribute> decltype(auto) get() const { return this->iter->lower.template get<Attribute>(); }" << fw::endl()
       << fw::fmt("Iterate{}& operator++() {{ this->iter = nullptr; return *this; }}", node.legacyId) << fw::endl()
       << "bool isLast() const { return this->iter == nullptr; }" << fw::endl()
       << "void setEnd() { this->iter = nullptr; }" << fw::endl()
       << fw::fmt("static void checkConcept() {{ static_assert(SteppingCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl();
   if (cursor.parent.valid())
      out << fw::fmt("auto begin{}() const {{ return Iterate{}(*this); }}", node.legacyId, node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Reference: `struct Iterate<N> : RefCursor<{beforeTree}::Iterate<M>>`. Its constructor argument follows how the
// before-tree built its Iterate<M> (CtorArg.hpp's ctorSource): its whole iterator as seen from here, or the parent's
// `parent.inner` (not `refCursor()`, which is flattened one level further).
void emitReference(const IRProgram& program, const IRIterator& iter, const IRCursor& cursor, const IRResolution& res, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   const IRIterator& before = program[cursor.beforeIter];
   const IRNode& beforeNode = program[cursor.beforeNode];
   const CtorSource source = ctorSource(res, cursor);
   if (source == CtorSource::Unresolved) // no rule covers this shape
      throw std::logic_error("GenViewCursor: no constructor rule for Iterate" + std::to_string(node.legacyId) + " of FactorizedTable" +
                             std::to_string(program[cursor.owner.owner()].legacyRootId) + " (ir/CtorArg.hpp): " + describeCtorGap(res, cursor));
   // A Persistent before-node has no Iterate<M> struct, only an `iter<M>` member: named by decltype (std::declval, as a
   // base-class list has no access to the enclosing iterator's members). A wrapped chain root is held as its rider, so
   // stepping the wrapper is a compile error.
   const std::optional<IRCursor> wrapped = res.beforeCursorStrict(cursor.beforeIter, cursor.beforeNodeInTree);
   const bool wrapsChainCursor = wrapped && wrapped->shape == CursorShape::Chain;
   if (wrapsChainCursor && cursor.ownership != Ownership::Rider)
      throw std::logic_error("GenViewCursor: Iterate" + std::to_string(node.legacyId) + " of FactorizedTable" +
                             std::to_string(program[cursor.owner.owner()].legacyRootId) + " wraps chain root " +
                             std::to_string(beforeNode.legacyId) + " but is not resolved as its rider (ResolveViewCursors.cpp)");
   // The view's own chain: its hashtable is the one the view's HashtableType names, filled by the view's lower iterator.
   const IterRef viewBuild = program[cursor.owner.owner()].lowerIter;
   // The lower half is a hashtable entry's value, so a cursor over it is built from that stored (pinned) iterator.
   const bool beforeIsStored = cursor.beforeIter == viewBuild && program[cursor.owner.owner()].lowerIsHashtableValue;
   const auto beforeName = [&] { return beforeIsStored ? storedIteratorName(program, cursor.beforeIter) : iteratorName(before); };
   const FWContainer innerType = source == CtorSource::PersistentBeforeMember ? fw::fmt("decltype(std::declval<{}::{}>().iter{})", treeName(program[cursor.beforeIter.owner()]), beforeName(), beforeNode.legacyId) : fw::fmt("{}::{}::Iterate{}{}", treeName(program[cursor.beforeIter.owner()]), beforeName(), beforeNode.legacyId, wrapsChainCursor ? "Rider" : "");
   const FWContainer entryArg = [&]() -> FWContainer {
      switch (source) {
         // The before-tree's parent cursor, built here from the half (CtorSource::ParentFromHalf).
         case CtorSource::ParentFromHalf: {
            // Built from the outermost ancestor inwards; a plain string, as fw::fmt would keep references to the
            // locals of the loop.
            const bool pinned = beforeIsStored && hasPinnedIterators(program, program[cursor.beforeIter.owner()]);
            const std::string scope = "FactorizedTable" + std::to_string(program[cursor.beforeIter.owner()].legacyRootId) +
               (pinned ? "::PinnedIterator" : "::FactorizedIterator") + std::to_string(before.legacyId) + "::Iterate";
            std::string arg = cursor.isUpperTree                ? "iter_.upper" :
               res.isChainBacked(program[cursor.owner.owner()]) ? (sizeSlot(program, viewBuild) ? "std::get<1>(iter_.lower->val)" : "iter_.lower->val") :
                                                                  "iter_.lower";
            for (NodeRef p : beforeParentChain(res, *beforeCursorOf(res, cursor)))
               arg = scope + std::to_string(program[p].legacyId) + "(" + arg + ")";
            return fw::fmt("{}", std::move(arg));
         }
         case CtorSource::WholeUpper: return fw::fmt("iter_.upper");
         case CtorSource::WholeLower: return fw::fmt("iter_.lower");
         // The chain entry's stored lower-tree iterator, the same expression as `chainValue` in GenView.cpp's
         // emitGetBody.
         case CtorSource::WholeChainValue: return chainEntryIterator(program, viewBuild, FWContainer("iter_.lower->val"));
         // The before-tree's own already-declared member, reached through its half, never through this tree's parent.
         case CtorSource::PersistentBeforeMember: return fw::fmt("iter_.{}.{}", program[cursor.owner.owner()].half(cursor.isUpperTree).member(), iteratorVar(beforeNode));
         // This tree's Persistent parent holds the before-tree's Iterate<P> as a named member.
         case CtorSource::AdoptedParentMember: return fw::fmt("iter_.iter{}", program[cursor.parent].legacyId);
         default: return fw::nop(); // ParentInner: chained from `parent.inner` below
      }
   }();
   const bool viaEnclosingIterator = source != CtorSource::ParentInner;

   // No `using RefCursor::RefCursor`: its forwarding constructor would beat the one below for a non-const iterator and
   // skip its transformation. Default construction is declared explicitly instead.
   out << fw::fmt("struct Iterate{} : RefCursor<{}> {{", node.legacyId, innerType) << fw::endl()
       << fw::fmt("Iterate{}() = default;", node.legacyId) << fw::endl();
   if (viaEnclosingIterator)
      out << fw::fmt("explicit Iterate{}(const {}& iter_) : RefCursor({}) {{}}", node.legacyId, iteratorName(iter), entryArg) << fw::endl();
   else
      out << fw::fmt("explicit Iterate{}(const Iterate{}& parent) : RefCursor(parent.inner) {{}}", node.legacyId, program[cursor.parent].legacyId) << fw::endl();
   out << fw::fmt("static void checkConcept() {{ static_assert(NodeCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl();
   if (viaEnclosingIterator)
      out << fw::fmt("auto begin{}() const {{ return Iterate{}(*this); }}", node.legacyId, node.legacyId) << fw::endl();
   else
      out << fw::fmt("static auto begin{}(const Iterate{}& parent) {{ return Iterate{}(parent); }}", node.legacyId, program[cursor.parent].legacyId, node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// ChainRoot: `template <typename Iter> struct Iterate<N>T : ChainCursor<Iter>`, the view's chain root when its
// iterator does not require it. The position is the iterator's `lower`, so the struct is named twice: `Iterate<N>`,
// the owner and only form that steps, and `Iterate<N>Rider` over a const iterator, held by every Reference to it.
void emitChainRoot(const IRProgram& program, const IRIterator& iter, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   const FWContainer chainValue = chainEntryIterator(program, program[iter.self.owner()].lowerIter, FWContainer("this->iter->lower->val"));
   out << "template <typename Iter>" << fw::endl()
       << fw::fmt("struct Iterate{0}T : ChainCursor<Iter> {{", node.legacyId) << fw::endl()
       << "using ChainCursor<Iter>::ChainCursor;" << fw::endl()
       << fw::fmt("auto& refCursor() const {{ return {}; }}", chainValue) << fw::endl()
       // element() is the storage tuple: one hop into the entry's stored iterator, through its root accessor (an Index
       // node's id is its lower tree's root id). getiter<N>(), not getiter<N>Ref(): only that one is dereferenceable
       // for a real and a single-node lower tree alike.
       << fw::fmt("decltype(auto) element() const {{ return *refCursor().getiter{}(); }}", node.legacyId) << fw::endl()
       << fw::fmt("template <auto Attribute> decltype(auto) get() const {{ return {}.template get<Attribute>(); }}", chainValue) << fw::endl()
       << fw::fmt("static void checkConcept() {{ static_assert(NodeCursor<Iterate{0}T> && SteppingCursor<Iterate{0}T> == ChainCursor<Iter>::steps); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl()
       << fw::fmt("using Iterate{0} = Iterate{0}T<{1}>;", node.legacyId, iteratorName(iter)) << fw::endl()
       << fw::fmt("using Iterate{0}Rider = Iterate{0}T<const {1}>;", node.legacyId, iteratorName(iter)) << fw::endl();
   if (cursor.parent.valid())
      out << fw::fmt("auto begin{0}() {{ return Iterate{0}(*this); }}", node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genViewCursors(const IRProgram& program, IterRef iterRef, const IRResolution& res, FileWriter& out) {
   const IRIterator& iter = program[iterRef];
   const IRCursorPlan& plan = res.viewCursors(iterRef);

   for (const IRCursor& cursor : plan.cursors) {
      switch (cursor.shape) {
         case CursorShape::Fixed:
            if (cursor.stepping == Stepping::Sentinel)
               emitLowerRoot(program, iter, cursor, out);
            else if (cursor.isUpperTree)
               emitForwardWhole(program, iter, cursor, out);
            else
               out << fw::fmt("// Iterate{0} not emitted: lower half, pinned -- get<>/getiter{0}Ref() forward to `lower`; nothing wraps it as a cursor (a view that did would need emitForwardWhole's lower mirror)", program[cursor.node].legacyId) << fw::endl();
            break;
         case CursorShape::Chain:
            emitChainRoot(program, iter, cursor, out);
            break;
         case CursorShape::Ref:
            emitReference(program, iter, cursor, res, out);
            break;
         case CursorShape::Adopted:
            break; // no struct of its own -- GenView.cpp's genViewAdditionalIterators declares the member instead
         case CursorShape::None:
            switch (cursor.deferred) {
               case Deferred::FreshNoSlots:
                  out << fw::fmt("// not generated yet: Iterate{} (branch 9 -- child-slot arithmetic for composed-tree nodes not covered by IRLayout::Slots)", program[cursor.node].legacyId) << fw::endl();
                  break;
               case Deferred::NestedComposed:
                  out << fw::fmt("// not generated yet: Iterate{} (nested composed subtree -- this merge's lower input was itself a composed tree, deeper view nesting not yet handled)", program[cursor.node].legacyId) << fw::endl();
                  break;
               case Deferred::LowerChainWrap: // deferred without a comment in the output
               case Deferred::No: break;
            }
            break;
         case CursorShape::List: break; // no view cursor takes this shape yet
      }
   }
}
// ---------------------------------------------------------------------------------------------------
