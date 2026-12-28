#pragma once
// ---------------------------------------------------------------------------------------------------
// Runtime bases for the generated `Iterate<N>` cursors. Contract: element() is the tuple the cursor points at;
// refCursor() is the underlying list cursor, flattened (a wrapper returns inner.refCursor()), for comparison and
// storage. Capabilities are declared (`static constexpr bool steps`), never probed from which members exist.
// ---------------------------------------------------------------------------------------------------
#include <concepts>
#include <type_traits>
#include <utility>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
template <typename C>
concept NodeCursor = requires(const C& c) {
   { c.element() };
   { c.refCursor() };
   { c == c } -> std::convertible_to<bool>;
};
template <typename C>
concept SteppingCursor = NodeCursor<C> && requires(C& c) {
   { ++c };
   { c.isLast() } -> std::convertible_to<bool>;
   { c.setEnd() };
};
// ---------------------------------------------------------------------------------------------------
// A node with its own cursor into its ListType<N>, walked independently -- the ordinary iterable node.
template <typename ListT>
struct ListCursor {
   using Cursor = typename ListT::Iterator;
   static constexpr bool steps = true;

   Cursor iter;

   ListCursor() = default;
   explicit ListCursor(Cursor iter_) : iter(std::move(iter_)) {}

   decltype(auto) element() const { return *iter; }
   auto& refCursor() const { return iter; }
   bool operator==(const ListCursor& o) const { return iter == o.iter; }

   ListCursor& operator++() {
      ++iter;
      return *this;
   }
   bool isLast() const { return iter.isLast(); }
   void setEnd() { iter.setEnd(); }
};
// ---------------------------------------------------------------------------------------------------
// A node another iterator walks: wraps that cursor. refCursor() returns inner.refCursor(), so indirection never
// accumulates across wrappers; get<Attribute>() forwards, as the node owns no tuple.
template <typename Inner>
struct RefCursor {
   static constexpr bool steps = Inner::steps;

   Inner inner;

   RefCursor() = default;
   // Constrained: a derived cursor inherits this constructor (`using RefCursor::RefCursor`), and unconstrained it
   // would win overload resolution over the derived cursor's own constructors for any rvalue argument, e.g. a
   // temporary parent cursor, then fail inside (an inner cursor cannot be built from the outer parent).
   template <typename I = Inner>
      requires std::is_constructible_v<Inner, I&&>
   explicit RefCursor(I&& i) : inner(std::forward<I>(i)) {}

   decltype(auto) element() const { return inner.element(); }
   decltype(auto) refCursor() const { return inner.refCursor(); }
   bool operator==(const RefCursor& o) const { return inner == o.inner; }

   template <auto Attribute>
   decltype(auto) get() const { return inner.template get<Attribute>(); }

   RefCursor& operator++()
      requires(Inner::steps)
   {
      ++inner;
      return *this;
   }
   bool isLast() const
      requires(Inner::steps)
   { return inner.isLast(); }
   void setEnd()
      requires(Inner::steps)
   { inner.setEnd(); }
};
// ---------------------------------------------------------------------------------------------------
// A node the enclosing iterator walks itself: no position of its own, a back-pointer to the iterator. Not a
// NodeCursor alone: the generated derived struct supplies refCursor()/element()/get<>(), which depend on the node.
// `steps` is false; a view's lower root adds sentinel stepping on the derived struct without redeclaring it.
template <typename Owner>
struct FixedCursor {
   static constexpr bool steps = false;

   const Owner* iter = nullptr;

   FixedCursor() = default;
   FixedCursor(const Owner& iter_) : iter(&iter_) {}
   FixedCursor(const FixedCursor&) = default;

   bool operator==(const FixedCursor& o) const { return iter == o.iter; }
};
// ---------------------------------------------------------------------------------------------------
// A view's chain root its iterator does not walk: the position is the iterator's `lower`, reached by several cursors.
// Only the owner `ChainCursor<Iter>` may move it; every other is a rider `ChainCursor<const Iter>`, which cannot step.
// Not a NodeCursor alone: the derived struct reads the chain entry (GenViewCursor.cpp's emitChainRoot).
template <typename Iter>
struct ChainCursor {
   static constexpr bool steps = !std::is_const_v<Iter>;

   Iter* iter = nullptr;

   ChainCursor() = default;
   explicit ChainCursor(Iter& iter_) : iter(&iter_) {}

   bool operator==(const ChainCursor& o) const { return iter == o.iter; }

   template <typename Self>
   Self& operator++(this Self& self)
      requires(steps)
   {
      self.iter->lower = self.iter->ht.lookupNext(self.iter->lower);
      return self;
   }
   bool isLast() const
      requires(steps)
   { return iter->lower == nullptr; }
   void setEnd()
      requires(steps)
   { iter->lower = nullptr; }
   // Back to the chain's head. Binding a cursor (`begin<N>()`) does not move the position, and an earlier walk
   // may have drained it, so an owner starting a walk over restarts first. Returns the cursor, so a walk can
   // start as `for (auto c = view.begin<N>().restart(); ...)`.
   template <typename Self>
   std::remove_cvref_t<Self> restart(this Self&& self)
      requires(steps)
   {
      self.iter->lower = self.iter->lowerBegin;
      return self;
   }
};
// ---------------------------------------------------------------------------------------------------
// A position that only names its element: what a hashtable value keeps of each cursor of the iterator it stores. A
// stored value is read, never stepped, so the element's address (8 bytes) is enough; it has no operator++. Built from a
// list cursor; an end cursor becomes nullptr.
template <typename List>
struct PinnedCursor {
   using Element = std::remove_reference_t<decltype(*std::declval<const typename List::Iterator&>())>;

   Element* elem = nullptr;

   PinnedCursor() = default;
   PinnedCursor(const typename List::Iterator& it) : elem(it.isLast() ? nullptr : &*it) {}

   Element& operator*() const { return *elem; }
   Element* operator->() const { return elem; }
   bool isLast() const { return elem == nullptr; }
   bool operator==(const PinnedCursor&) const = default;
};
// The type of an iterator's cursor member over `List`: the list's own cursor in the iterator that scans, a PinnedCursor
// in the one a hashtable stores (`FactorizedIterator<N>T<Pinned>`).
template <bool Pinned, typename List>
using CursorOf = std::conditional_t<Pinned, PinnedCursor<List>, typename List::Iterator>;
// ---------------------------------------------------------------------------------------------------
// A cursor past its end, built without a list: what a view's constructor gives a digit whose parent digit already
// stands past its own list. Its settle loop then steps to the first valid position. A cursor that does not step has no
// end and stays default-constructed.
template <typename C>
C atEnd() {
   C c;
   if constexpr (C::steps)
      c.setEnd();
   return c;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
