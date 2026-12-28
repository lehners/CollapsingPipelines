#pragma once
// ---------------------------------------------------------------------------------------------------
// Runtime bases for the generated `Iterate<N>` node cursors. Codegen derives from these and adds only
// what is genuinely node-specific: the constructor that reaches the node from its parent, and the
// `get<Attribute>()` overloads that map pushback-enum values onto tuple indices.
// ---------------------------------------------------------------------------------------------------
#include <cstddef>
#include <utility>

template <typename T>
concept HasDeref = requires(const T& i) { *i; };
template <typename T>
concept HasIncr = requires(T& i) { ++i; };
template <typename T>
concept HasIsLast = requires(const T& i) { i.isLast(); };
template <typename T>
concept HasSetEnd = requires(T& i) { i.setEnd(); };
template <typename T>
concept HasEmpty = requires(const T& i) { i.empty(); };

template <typename BaseIterator>
struct ReferenceIterator {
   BaseIterator inner;

   template <class I = BaseIterator>
   explicit ReferenceIterator(I&& i) : inner(std::forward<I>(i)) {}

   ReferenceIterator() = default;

   auto& refCursor() const { return inner; }

   template <auto A>
   auto& get() const { return inner.template get<A>(); }

   bool operator==(const ReferenceIterator& o) const { return inner == o.inner; }

   template <class I = BaseIterator>
   auto operator*() const
      requires HasDeref<I>
   { return *inner; }

   template <class I = BaseIterator>
   ReferenceIterator& operator++()
      requires HasIncr<I>
   {
      ++inner;
      return *this;
   }

   template <class I = BaseIterator>
   bool isLast() const
      requires HasIsLast<I>
   { return inner.isLast(); }

   template <class I = BaseIterator>
   void setEnd()
      requires HasSetEnd<I>
   { inner.setEnd(); }

   template <class I = BaseIterator>
   bool empty() const
      requires HasEmpty<I>
   { return inner.empty(); }
};

// ---------------------------------------------------------------------------------------------------
// A node that owns its own cursor into a ListType<N>. This is the ordinary "iterable node" shape and
// by far the most frequent one. The member is called `iter` because generated code reaches it directly.
template <typename ListT>
struct ListIterator {
   using Cursor = typename ListT::Iterator;
   Cursor iter;

   ListIterator() = default;
   explicit ListIterator(Cursor iter_) : iter(std::move(iter_)) {}

   auto& refCursor() const { return iter; }
   const Cursor operator*() const { return iter; }
   ListIterator& operator++() {
      ++iter;
      return *this;
   }
   bool isLast() const { return iter.isLast(); }
   bool operator==(const ListIterator& o) const { return iter == o.iter; }
   void setEnd() { iter.setEnd(); }
   bool empty() const { return isLast(); }
   size_t size() const { return 1; }
};
// ---------------------------------------------------------------------------------------------------
// A node that is already flat in the enclosing iterator, so it only forwards attribute access. Deliberately provides
// neither `operator++` nor `isLast`, so HasIncr/HasIsLast stay false for a ReferenceIterator wrapping one; a generated
// struct that steps by a nullptr sentinel declares them itself.
template <typename OwnerT>
struct PseudoListIterator {
   const OwnerT* iter = nullptr;

   PseudoListIterator() = default;
   PseudoListIterator(const OwnerT& iter_) : iter(&iter_) {}
   PseudoListIterator(const PseudoListIterator& other) = default;
};
// ---------------------------------------------------------------------------------------------------
// A node positioned by a hashtable view rather than by a list cursor. The chain position lives in the
// view (`htv->lower`), not here, so copies share it.
// HTVT may be const-qualified for the read-only variants.
template <typename HTVT>
struct HTChainIterator {
   HTVT* htv = nullptr;

   HTChainIterator() = default;
   // Intentionally not explicit: generated `relink<N>` uses copy-list-init, `return { *this };`.
   HTChainIterator(HTVT& htv_) : htv(&htv_) {}
   explicit HTChainIterator(HTVT* htv_) : htv(htv_) {}

   bool operator==(const HTChainIterator& o) const { return o.htv == htv; }
   void setEnd() { htv = nullptr; }
   // Whether the view has run off the end of its hash chain. Exposed under a neutral name because the
   // three generated variants differ in whether they surface it as isLast(), as empty(), or not at all
   // -- and those differences are load-bearing for the HasIsLast/HasEmpty concepts above.
   bool chainExhausted() const { return htv == nullptr || htv->lower == nullptr; }
};
// ---------------------------------------------------------------------------------------------------
// The lower-root variant, which additionally walks the hash chain.
template <typename HTVT>
struct HTChainStepIterator : HTChainIterator<HTVT> {
   using HTChainIterator<HTVT>::HTChainIterator;

   HTChainStepIterator& operator++() {
      this->htv->lower = this->htv->ht.lookupNext(this->htv->lower);
      return *this;
   }
   bool isLast() const { return this->chainExhausted(); }
};