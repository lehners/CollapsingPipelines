#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/CtorArg.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// Questions about a view iterator's cursor plan that several emitters ask; answered from the plan, never re-derived.
// ---------------------------------------------------------------------------------------------------
/// Whether `ref`'s cursor in view iterator `iter` is ForwardWhole (Fixed, not stepping): the size walk's case-1 chain
/// wrap needs the shape.
inline bool isForwardWhole(const IRResolution& res, IterRef iter, NodeRef ref) {
   const IRCursor* c = cursorIn(res.viewCursors(iter), ref);
   return c != nullptr && c->shape == CursorShape::Fixed && c->stepping == Stepping::None;
}
/// Whether `ref` is a Persistent member of view iterator `iter` that does not step (cursorSteps): it has no isLast(),
/// the digit it is carried into decides.
inline bool isNonSteppingPersistent(const IRResolution& res, IterRef iter, NodeRef ref) {
   const IRCursor* c = cursorIn(res.viewCursors(iter), ref);
   return c != nullptr && c->shape == CursorShape::Adopted && !cursorSteps(res, *c);
}
/// Whether `tree`'s iterator `iter` declares a `getiter<N>Ref()` for `ref` (view or real tree), by the conditions of
/// GenView.cpp's emitViewGetIteratorRefBody. A real tree declares one for its root and every node reached through
/// required nodes, but not below a walked ChainList, where the entry pins nodes. Append's HTV cache key holds exactly
/// these positions.
[[nodiscard]] bool declaresGetIterRef(const IRResolution& res, TreeRef tree, IterRef iter, NodeRef ref);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
