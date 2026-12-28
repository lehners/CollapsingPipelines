#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRCursor.hpp"
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRResolution.hpp"
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// What an emitted `Iterate<N>`'s constructor takes, a fact of the before-tree: the whole iterator as seen from the
/// view (`Enclosing`), the parent's wrapped cursor `parent.inner` (`Parent`), or nothing a wrapper can call (`None`: a
/// real root ListCursor, a delegated real Ref, a Persistent member). Holds across any number of views.
enum class CtorSignature : uint8_t { Enclosing,
                                     Parent,
                                     None };
/// The argument a view's `Iterate<N> : RefCursor<…>` passes on.
enum class CtorSource : uint8_t {
   ParentInner, ///< `parent.inner` -- the before-tree's constructor takes a parent cursor
   WholeUpper, ///< `iter_.upper` -- the before-tree is the upper half, and takes its whole iterator
   WholeLower, ///< `iter_.lower` -- the before-tree is the lower half (not chain-backed), and takes its whole iterator
   WholeChainValue, ///< the chain entry's stored lower-tree iterator -- lower half of a chain-backed view
   PersistentBeforeMember, ///< `iter_.{half}.iter{N}` -- the before-tree's node is Persistent: no struct, only a member
   AdoptedParentMember, ///< `iter_.iter{P}` -- takes a parent cursor, and this view's parent is Persistent
   ParentFromHalf, ///< `{before}::Iterate{P}(<half>)` -- takes a parent cursor that this view has not got as one (its parent
   ///< is Fixed), so it builds the before-tree's parent cursor from its half, as that one takes its whole iterator
   Unresolved, ///< no rule yet (no before-cursor, or a parent shape the rule does not cover)
};
// ---------------------------------------------------------------------------------------------------
inline const IRCursor* cursorIn(const IRCursorPlan& plan, NodeRef node) {
   for (const IRCursor& c : plan.cursors)
      if (c.node == node)
         return &c;
   return nullptr;
}
inline const IRCursorPlan& planOf(const IRResolution& res, IterRef iter) {
   return res.program()[iter.owner()].isComposed ? res.viewCursors(iter) : res.realCursors(iter);
}
/// The before-tree's cursor for a view cursor's node, real or composed, keyed on the navigation identity.
inline const IRCursor* beforeCursorOf(const IRResolution& res, const IRCursor& cursor) {
   if (!cursor.beforeIter.valid() || !cursor.beforeNodeInTree.valid())
      return nullptr;
   return cursorIn(planOf(res, cursor.beforeIter), cursor.beforeNodeInTree);
}
// ---------------------------------------------------------------------------------------------------
/// Whether `cursor` really advances -- NodeCursor.hpp's compile-time `steps`. `stepping` alone does not answer it for a
/// view: a Persistent member or a Ref holds a copy of the before-tree's `Iterate<M>` and steps exactly when that one
/// does; over a real tree's FixedCursor it is one value per position, no odometer digit.
inline bool cursorSteps(const IRResolution& res, const IRCursor& cursor) {
   // A Ref below a ChainList (LAZY) steps when the build side's cursor does: the real tree never steps it, but a view
   // holding it as a Persistent member walks the node's list within the entry.
   if (cursor.shape == CursorShape::Ref && cursor.anchorChain.valid()) {
      const IRCursor* delegate = cursorIn(planOf(res, cursor.delegate), cursor.delegateNode);
      if (delegate == nullptr)
         throw std::logic_error("cursorSteps: no build-side cursor for node " + std::to_string(res.program()[cursor.node].legacyId));
      return cursorSteps(res, *delegate);
   }
   if (cursor.shape == CursorShape::Adopted || cursor.stepping == Stepping::Forwarded) {
      const IRCursor* before = beforeCursorOf(res, cursor);
      if (before == nullptr)
         throw std::logic_error("cursorSteps: no before-tree cursor for node " + std::to_string(res.program()[cursor.node].legacyId) +
                                ", so whether it steps is unknown");
      return cursorSteps(res, *before);
   }
   return cursor.stepping != Stepping::None;
}
// ---------------------------------------------------------------------------------------------------
/// A real tree's cursor (GenCursor.cpp), given its parent's (nullptr at the root). A `ListCursor` whose parent
/// is not one -- the frontier -- has no `Iterate<P>` to start from and reads its list off the whole iterator.
inline CtorSignature realCtorSignature(const IRCursor& cursor, const IRCursor* parent) {
   switch (cursor.shape) {
      case CursorShape::Fixed: return CtorSignature::Enclosing;
      case CursorShape::List:
         if (parent == nullptr)
            return CtorSignature::None;
         return parent->shape == CursorShape::List ? CtorSignature::Parent : CtorSignature::Enclosing;
      default: return CtorSignature::None;
   }
}
// ---------------------------------------------------------------------------------------------------
inline CtorSource ctorSource(const IRResolution& res, const IRCursor& cursor);
inline CtorSignature ctorSignature(const IRResolution& res, const IRCursor& cursor);
// ---------------------------------------------------------------------------------------------------
/// Resolves IRCursor::chainCtor for a real tree's Ref below a ChainList; IRResolution::realCursors stores it.
inline ChainRefCtor resolveChainRefCtor(const IRResolution& res, const IRCursor& cursor) {
   if (cursor.shape != CursorShape::Ref || !cursor.anchorChain.valid() || !cursor.parent.valid())
      return ChainRefCtor::None;
   const IRCursor* delegate = cursorIn(planOf(res, cursor.delegate), cursor.delegateNode);
   const IRCursor* parent = cursorIn(res.realCursors(cursor.owner), cursor.parent);
   if (delegate == nullptr || parent == nullptr)
      return ChainRefCtor::None;
   const bool parentBelowSameAnchor = parent->shape == CursorShape::Ref && parent->anchorChain == cursor.anchorChain && parent->delegate == cursor.delegate &&
      parent->chainCtor != ChainRefCtor::None;
   switch (ctorSignature(res, *delegate)) {
      case CtorSignature::Enclosing:
         if (cursor.parent == cursor.anchorChain && (parent->shape == CursorShape::List || parent->shape == CursorShape::Fixed))
            return ChainRefCtor::FromAnchorEntry;
         return parentBelowSameAnchor ? ChainRefCtor::FromAncestorEntry : ChainRefCtor::None;
      case CtorSignature::Parent:
         return parentBelowSameAnchor && parent->delegateNode == delegate->parent ? ChainRefCtor::FromParentInner : ChainRefCtor::None;
      case CtorSignature::None: return ChainRefCtor::None;
   }
   return ChainRefCtor::None;
}
// ---------------------------------------------------------------------------------------------------
inline CtorSignature ctorSignature(const IRResolution& res, const IRCursor& cursor) {
   const IRProgram& program = res.program();
   if (!program[cursor.owner.owner()].isComposed) {
      if (cursor.anchorChain.valid())
         return cursor.chainCtor == ChainRefCtor::None ? CtorSignature::None : CtorSignature::Parent;
      return realCtorSignature(cursor, cursor.parent.valid() ? cursorIn(res.realCursors(cursor.owner), cursor.parent) : nullptr);
   }
   switch (cursor.shape) {
      case CursorShape::Fixed:
      case CursorShape::Chain: return CtorSignature::Enclosing;
      case CursorShape::Ref:
         switch (ctorSource(res, cursor)) {
            case CtorSource::ParentInner: return CtorSignature::Parent;
            case CtorSource::Unresolved: return CtorSignature::None;
            default: return CtorSignature::Enclosing;
         }
      default: return CtorSignature::None;
   }
}
// ---------------------------------------------------------------------------------------------------
/// For `CtorSource::ParentFromHalf`: the before-tree nodes whose cursors are built one from the next, from the nearest
/// ancestor of `before`'s parent whose cursor takes the whole iterator (first) down to that parent (last); empty when
/// no such ancestor is reached through parent-taking cursors only.
inline std::vector<NodeRef> beforeParentChain(const IRResolution& res, const IRCursor& before) {
   std::vector<NodeRef> chain;
   for (NodeRef p = before.parent; p.valid();) {
      const IRCursor* cursor = cursorIn(planOf(res, before.owner), p);
      if (cursor == nullptr)
         return {};
      chain.insert(chain.begin(), p);
      switch (ctorSignature(res, *cursor)) {
         case CtorSignature::Enclosing: return chain;
         case CtorSignature::Parent: p = cursor->parent; break;
         case CtorSignature::None: return {};
      }
   }
   return {};
}
// ---------------------------------------------------------------------------------------------------
inline CtorSource ctorSource(const IRResolution& res, const IRCursor& cursor) {
   const IRProgram& program = res.program();
   const IRCursor* before = beforeCursorOf(res, cursor);
   if (before == nullptr)
      return CtorSource::Unresolved;
   if (before->shape == CursorShape::Adopted)
      return CtorSource::PersistentBeforeMember;
   switch (ctorSignature(res, *before)) {
      case CtorSignature::Enclosing:
         if (cursor.isUpperTree)
            return CtorSource::WholeUpper;
         return res.isChainBacked(program[cursor.owner.owner()]) ? CtorSource::WholeChainValue : CtorSource::WholeLower;
      case CtorSignature::Parent: {
         const IRCursor* parent = cursor.parent.valid() ? cursorIn(res.viewCursors(cursor.owner), cursor.parent) : nullptr;
         if (parent == nullptr)
            return CtorSource::Unresolved;
         if (parent->shape == CursorShape::Adopted)
            return CtorSource::AdoptedParentMember;
         if (parent->shape == CursorShape::Ref && ctorSource(res, *parent) != CtorSource::Unresolved)
            return CtorSource::ParentInner;
         // The view fixes the parent itself (a Fixed cursor), so it has no before-tree cursor to hand on: it builds
         // the before-tree's own parent cursor from the same half -- directly when that one takes its whole iterator,
         // else from its own parent's, up to the nearest ancestor that does (beforeParentChain).
         if (parent->shape == CursorShape::Fixed && !beforeParentChain(res, *before).empty())
            return CtorSource::ParentFromHalf;
         return CtorSource::Unresolved;
      }
      case CtorSignature::None: return CtorSource::Unresolved;
   }
   return CtorSource::Unresolved;
}
// ---------------------------------------------------------------------------------------------------
/// What a Persistent view cursor's initial `{half}.begin{N}(…)` passes, for one that is not a copy of a Persistent
/// before-member: nothing, the parent's member, or the before-tree's parent cursor built from the half.
enum class BeginArg : uint8_t {
   Nothing, ///< the before-tree's cursor takes its whole iterator
   ParentMember, ///< `iter{P}` -- it takes a parent cursor, and this view's parent is Persistent
   ParentFromHalf, ///< `{before}::Iterate{P}(<half>)` -- it takes a parent cursor this view has not got as one (its parent
   ///< is Fixed, at the half's own position), built as CtorSource::ParentFromHalf builds it (beforeParentChain)
};
/// The same signature question as `ctorSource`, asked from the call site instead of the struct; nullopt where not
/// covered.
inline std::optional<BeginArg> beginArg(const IRResolution& res, const IRCursor& cursor) {
   const IRCursor* before = beforeCursorOf(res, cursor);
   if (before == nullptr)
      return std::nullopt;
   switch (ctorSignature(res, *before)) {
      case CtorSignature::Enclosing: return BeginArg::Nothing;
      case CtorSignature::Parent: {
         const IRCursor* parent = cursor.parent.valid() ? cursorIn(res.viewCursors(cursor.owner), cursor.parent) : nullptr;
         if (parent != nullptr && parent->shape == CursorShape::Adopted)
            return BeginArg::ParentMember;
         if (parent != nullptr && parent->shape == CursorShape::Fixed && !beforeParentChain(res, *before).empty())
            return BeginArg::ParentFromHalf;
         return std::nullopt;
      }
      case CtorSignature::None: return std::nullopt;
   }
   return std::nullopt;
}
// ---------------------------------------------------------------------------------------------------
/// Why the rule above found nothing for `cursor`, for the refusal's message: the shapes it was asked about.
inline std::string describeCtorGap(const IRResolution& res, const IRCursor& cursor) {
   static constexpr const char* shapes[] = {"List", "Fixed", "Ref", "Chain", "Adopted", "None"};
   static constexpr const char* signatures[] = {"Enclosing", "Parent", "None"};
   const IRProgram& program = res.program();
   std::string out = std::string("cursor ") + shapes[static_cast<int>(cursor.shape)];
   const IRCursor* before = beforeCursorOf(res, cursor);
   if (before == nullptr)
      return out + ", no before-tree cursor";
   out += std::string(", before-tree ") + (program[before->owner.owner()].isComposed ? "view " : "real ") + "FactorizedTable" +
      std::to_string(program[before->owner.owner()].legacyRootId) + " cursor " + shapes[static_cast<int>(before->shape)] + " taking " +
      signatures[static_cast<int>(ctorSignature(res, *before))];
   const IRCursor* parent = cursor.parent.valid() ? cursorIn(res.viewCursors(cursor.owner), cursor.parent) : nullptr;
   out += parent == nullptr ? ", no parent cursor" : std::string(", parent cursor ") + shapes[static_cast<int>(parent->shape)];
   if (before->anchorChain.valid()) {
      // a real tree's Ref below a ChainList: why resolveChainRefCtor found no constructor
      const IRCursor* delegate = cursorIn(planOf(res, before->delegate), before->delegateNode);
      const IRCursor* beforeParent = before->parent.valid() ? cursorIn(res.realCursors(before->owner), before->parent) : nullptr;
      out += std::string("; build-side cursor ") + (delegate == nullptr ? "missing" : std::string(shapes[static_cast<int>(delegate->shape)]) + " taking " + signatures[static_cast<int>(ctorSignature(res, *delegate))]);
      out += std::string(", its parent ") + (before->parent == before->anchorChain ? "is the anchor" : "is below the anchor") + " (" +
         (beforeParent == nullptr ? "no cursor" : shapes[static_cast<int>(beforeParent->shape)]) + ")";
   }
   return out;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
