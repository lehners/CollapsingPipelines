#include "factDB/newftree/gen/GenCursor.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/ResolveCursors.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <stdexcept>
#include <string>
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// One `get<Attribute>()` per child of `node`, reading the child's slot of `element()` -- the surface a child cursor's
// constructor reads. Typed on the child's own `PBEnum<C>`: two `template <auto>` overloads differing only in their
// body would be one signature.
void emitChildAccessors(const IRProgram& program, const std::unordered_map<NodeRef, const IRCursor*>& byNode, NodeRef ref, FileWriter& out) {
   for (NodeRef child : program[ref].children) {
      const IRCursor& childCursor = *byNode.at(child);
      if (!childCursor.slotInParent)
         throw std::logic_error("emitChildAccessors: node " + std::to_string(program[child].legacyId) + " of FactorizedTable" +
                                std::to_string(program[child.owner()].legacyRootId) + " has no slot in its parent " +
                                std::to_string(program[ref].legacyId) + ", but the parent's cursor declares an accessor for it");
      out << fw::fmt("template <{} Attribute> {}& get() const {{ return std::get<{}>(this->element()); }}", pbEnum(program[child]), listTypeName(program[child]), *childCursor.slotInParent) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
// `struct Iterate<N> : FixedCursor<FactorizedIterator<K>>` for a node the iterator requires. `refCursor()` reads the
// owner through `getiter<N>Ref()`: the cursor is a separate object holding a pointer to the iterator.
void emitFixedCursor(const IRProgram& program, const IRIterator& iter, const LayoutMap& layout, const std::unordered_map<NodeRef, const IRCursor*>& byNode, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   declcheck::use(declcheck::Member::GetIterRef, program[iter.self.owner()].legacyRootId, iter.legacyId, node.legacyId, "GenCursor.cpp's emitFixedCursor");
   // Nested in FactorizedIterator<N>T<Pinned>: the base depends on the template, so its constructors are named in full.
   out << fw::fmt("struct Iterate{} : FixedCursor<{}> {{", node.legacyId, iteratorTemplateName(iter)) << fw::endl()
       << fw::fmt("using FixedCursor<{}>::FixedCursor;", iteratorTemplateName(iter)) << fw::endl()
       << fw::fmt("Iterate{}() = default;", node.legacyId) << fw::endl()
       << fw::fmt("auto& refCursor() const {{ return this->iter->getiter{}Ref(); }}", node.legacyId) << fw::endl()
       << "decltype(auto) element() const { return *refCursor(); }" << fw::endl()
       << fw::fmt("template <{} Attribute> decltype(auto) get() const {{ return this->iter->template get<Attribute>(); }}", pbEnum(node)) << fw::endl();
   // A ChainList node's children hang off its current entry's stored iterator, not off a slot of its element: no child
   // accessor, as in emitOwnedCursor (it would read slot 0, the entry's cached size).
   if (layout.at(cursor.node).kind != IRLayout::Kind::ChainList)
      emitChildAccessors(program, byNode, cursor.node, out);
   // The concept check sits in a member function body: those are checked once the outermost class is complete, a bare
   // static_assert in the class body immediately, before refCursor()/element() are usable.
   out << fw::fmt("static void checkConcept() {{ static_assert(NodeCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl();
   if (cursor.parent.valid())
      out << fw::fmt("auto begin{}() const {{ return Iterate{}(*this); }}", node.legacyId, node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// `struct Iterate<N> : ListCursor<ListType<N>>`, the ordinary iterable node; ListCursor provides refCursor().
void emitOwnedCursor(const IRProgram& program, const IRTree& tree, const IRIterator& iter, const LayoutMap& layout, const std::unordered_map<NodeRef, const IRCursor*>& byNode, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   const bool hasParent = cursor.parent.valid();
   // The frontier: a parent that is not a ListCursor has no `Iterate<P>` to build from, so the cursor reads its list
   // through the enclosing iterator's get<Attribute>() (CtorArg.hpp's realCtorSignature, which a wrapping view asks).
   const bool frontier = hasParent && realCtorSignature(cursor, byNode.at(cursor.parent)) == CtorSignature::Enclosing;
   const FWContainer pivot = pbEnumValue(tree, *node.ius.front());

   // Default construction (not inherited with the constructors) is what atEnd needs: a view's constructor gives a digit
   // over this node that cursor when the digit's parent is already past its list (GenView.cpp's genViewConstructor).
   out << fw::fmt("struct Iterate{} : ListCursor<{}> {{", node.legacyId, listTypeName(node)) << fw::endl()
       << "using ListCursor::ListCursor;" << fw::endl()
       << fw::fmt("Iterate{}() = default;", node.legacyId) << fw::endl();
   if (hasParent && !frontier)
      out << fw::fmt("explicit Iterate{}(const Iterate{}& parent) : ListCursor(parent.template get<{}>().begin()) {{}}", node.legacyId, program[cursor.parent].legacyId, pivot) << fw::endl();
   if (frontier)
      out << fw::fmt("explicit Iterate{}(const {}& iter_) : ListCursor(iter_.template get<{}>().begin()) {{}}", node.legacyId, iteratorTemplateName(iter), pivot) << fw::endl();

   // A ChainList: element() is the chain entry, so get<Attribute>() forwards to the entry's stored iterator.
   if (layout.at(cursor.node).kind == IRLayout::Kind::ChainList) {
      const FWContainer chainValue = chainEntryIterator(program, chainBuild(program, layout, cursor.node), FWContainer("this->element()"));
      out << fw::fmt("template <{} Attribute> decltype(auto) get() const {{ return {}.get<Attribute>(); }}", pbEnum(node), chainValue) << fw::endl();
   } else {
      const auto& slots = layout.at(cursor.node).slots;
      out << fw::pushSeparator("else ") << fw::fmt("template <{} Attribute> decltype(auto) get() const {{", pbEnum(node)) << fw::endl();
      for (size_t i = 0; i != node.ius.size(); ++i)
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}::{}) return std::get<{}>(this->element());", pbEnum(node), node.ius[i], slots.ius[i]) << fw::endl();
      out << "}" << fw::endl() << fw::popSeparator();
   }
   // A ChainList's children hang off the entry's stored iterator, not off a slot: no child accessors.
   if (layout.at(cursor.node).kind != IRLayout::Kind::ChainList)
      emitChildAccessors(program, byNode, cursor.node, out);
   // Same deferred-parsing reasoning as emitFixedCursor's checkConcept(): keep the static_assert inside a
   // member function body so it lands in the same deferred pass as this struct's own get()/element() above.
   out << fw::fmt("static void checkConcept() {{ static_assert(SteppingCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
       << "};" << fw::endl();

   if (hasParent && !frontier)
      out << fw::fmt("static auto begin{}(const Iterate{}& parent) {{ return Iterate{}(parent); }}", node.legacyId, program[cursor.parent].legacyId, node.legacyId) << fw::endl();
   if (frontier)
      out << fw::fmt("auto begin{}() const {{ return Iterate{}(*this); }}", node.legacyId, node.legacyId) << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// `struct Iterate<N> : RefCursor<{delegate}::Iterate<M>>`: a node another iterator fixes. RefCursor forwards element(),
// refCursor() and get<>(); no get<> may be added here, as it would hide every inherited overload. A Ref below a
// ChainList (LAZY) gets the constructor and begin<N>() a view over this tree calls (IRCursor::chainCtor).
void emitDelegatedCursor(const IRProgram& program, const LayoutMap& layout, const IRCursor& cursor, FileWriter& out) {
   const IRNode& node = program[cursor.node];
   const IRIterator& delegate = program[cursor.delegate];
   const IRNode& delegateNode = program[cursor.delegateNode];
   // A constructible one (below a ChainList) is built from a chain entry's value, the delegate's stored (pinned)
   // instance, and keeps it (`entry`), from which a Ref further below whose build-side cursor takes that whole iterator
   // is built (FromAncestorEntry).
   const ChainRefCtor ctor = cursor.chainCtor;
   const auto delegateName = [&] { return ctor != ChainRefCtor::None ? storedIteratorName(program, cursor.delegate) : iteratorName(delegate); };
   // Always tree-qualified: unqualified, a delegate in another tree would name this tree's same-numbered iterator.
   out << fw::fmt("struct Iterate{} : RefCursor<{}::{}::Iterate{}> {{", node.legacyId, treeName(program[cursor.delegate.owner()]), delegateName(), delegateNode.legacyId) << fw::endl()
       << "using RefCursor::RefCursor;" << fw::endl()
       << fw::fmt("Iterate{}() = default;", node.legacyId) << fw::endl();
   if (ctor != ChainRefCtor::None)
      out << fw::fmt("const {}::{}* entry = nullptr;", treeName(program[cursor.delegate.owner()]), delegateName()) << fw::endl();
   switch (ctor) {
      case ChainRefCtor::FromAncestorEntry:
         out << fw::fmt("explicit Iterate{}(const Iterate{}& parent) : RefCursor(*parent.entry), entry(parent.entry) {{}}", node.legacyId,
                        program[cursor.parent].legacyId)
             << fw::endl();
         break;
      case ChainRefCtor::FromAnchorEntry:
         out << fw::fmt("explicit Iterate{}(const Iterate{}& parent) : RefCursor({}), entry(&{}) {{}}", node.legacyId, program[cursor.parent].legacyId,
                        chainEntryIterator(program, chainBuild(program, layout, cursor.anchorChain), fw::fmt("parent.element()")),
                        chainEntryIterator(program, chainBuild(program, layout, cursor.anchorChain), fw::fmt("parent.element()")))
             << fw::endl();
         break;
      case ChainRefCtor::FromParentInner:
         out << fw::fmt("explicit Iterate{}(const Iterate{}& parent) : RefCursor(parent.inner), entry(parent.entry) {{}}", node.legacyId,
                        program[cursor.parent].legacyId)
             << fw::endl();
         break;
      case ChainRefCtor::None: break;
   }
   out
      // Same deferred-parsing reasoning as emitFixedCursor/emitOwnedCursor's checkConcept(): a bare
      // static_assert here would run before RefCursor<...>'s own deduced members are resolved.
      << fw::fmt("static void checkConcept() {{ static_assert(NodeCursor<Iterate{}>); }}", node.legacyId) << fw::endl()
      << "};" << fw::endl();
   // The factory a view's Persistent member over this node is begun with (GenView.cpp, `beginArg`), as for
   // an owned cursor built from its parent.
   if (cursor.chainCtor != ChainRefCtor::None)
      out << fw::fmt("static auto begin{}(const Iterate{}& parent) {{ return Iterate{}(parent); }}", node.legacyId, program[cursor.parent].legacyId, node.legacyId)
          << fw::endl();
   out << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genCursors(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, const IRResolution& res, FileWriter& out) {
   const IRTree& tree = program[iterRef.owner()];
   const IRIterator& iter = program[iterRef];
   const IRCursorPlan& plan = res.realCursors(iterRef);

   std::unordered_map<NodeRef, const IRCursor*> byNode;
   byNode.reserve(plan.cursors.size());
   for (const IRCursor& cursor : plan.cursors)
      byNode.emplace(cursor.node, &cursor);

   for (const IRCursor& cursor : plan.cursors) {
      switch (cursor.shape) {
         case CursorShape::Fixed: emitFixedCursor(program, iter, layout, byNode, cursor, out); break;
         case CursorShape::List: emitOwnedCursor(program, tree, iter, layout, byNode, cursor, out); break;
         case CursorShape::Ref: emitDelegatedCursor(program, layout, cursor, out); break;
         default: break; // the real-tree resolver produces no other shape
      }
   }
}
// ---------------------------------------------------------------------------------------------------
