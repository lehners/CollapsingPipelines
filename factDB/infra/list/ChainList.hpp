#pragma once
// ---------------------------------------------------------------------------------------------------
#include <atomic>
#include <cassert>
#include <cstddef>
#include <stdexcept>
#include <tuple>
// ---------------------------------------------------------------------------------------------------
template <typename HashtableType>
class ChainList {
   public:
   using ElementType = HashtableType::ValueType;
   using EntryPtr = HashtableType::Entry*;

   private:
   EntryPtr chain = nullptr;

   public:
   template <bool IsConst>
   class iterator_base {
      public:
      using ElementTypePtr = std::conditional_t<IsConst, const ElementType*, ElementType*>;
      using ElementTypeRef = std::conditional_t<IsConst, const ElementType&, ElementType&>;
      using pointer = ElementTypePtr;
      using reference = ElementTypeRef;

      private:
      EntryPtr curChainPtr = nullptr;

      public:
      iterator_base() = default;
      explicit iterator_base(EntryPtr chain) : curChainPtr(chain) {}

      [[gnu::always_inline]] iterator_base& operator++() {
         curChainPtr = HashtableType::lookupNext(curChainPtr);
         return *this;
      }

      [[gnu::always_inline]] iterator_base& operator+=(const size_t diff) {
         for (size_t i = 0; i < diff; ++i)
            ++*this;
         return *this;
      }

      iterator_base operator+(size_t diff) const {
         iterator_base tmp = *this;
         return tmp += diff;
      }

      /// compare two iterators for equality
      bool operator==(const iterator_base& other) const { return curChainPtr == other.curChainPtr; }
      /// compare two iterators for inequality
      bool operator!=(const iterator_base& other) const { return !(*this == other); }

      /// Dereference
      [[nodiscard]] reference operator*() const { return curChainPtr->val; }
      /// Member access
      [[nodiscard]] pointer operator->() const { return &curChainPtr->val; }

      /// sets the iterator to the end
      void setEnd() {
         curChainPtr = nullptr;
      }
      /// is the iterator at the end?
      [[nodiscard]] bool isLast() const {
         return curChainPtr == nullptr;
      }
   };

   using const_iterator = iterator_base<true>;
   using iterator = iterator_base<false>;
   using Iterator = iterator;
   using ConstIterator = const_iterator;

   [[nodiscard]] bool empty() const { return chain == nullptr; }
   [[nodiscard]] size_t size() const {
      size_t s = 0;
      for (auto c = chain; c != nullptr; c = HashtableType::lookupNext(c))
         s++;
      return s;
   }

   /// The sum of `entryCount(entry)` over the chain, memoized in the head entry's size slot (its hashtable value's
   /// `std::get<0>`), so that every list holding this chain -- every element of a Reference onto it -- walks it once.
   /// Only for a hashtable whose entries do not keep their own count in that slot, and once every entry's count is
   /// final. 0 means "not computed yet": a chain summing to 0 is walked again. Relaxed atomics: every writer stores the
   /// same sum.
   template <typename EntryCount>
   [[nodiscard]] size_t cachedEntrySum(EntryCount&& entryCount) const {
      if (chain == nullptr)
         return 0;
      std::atomic_ref<size_t> slot(std::get<0>(chain->val));
      if (const size_t cached = slot.load(std::memory_order_relaxed); cached != 0)
         return cached;
      size_t sum = 0;
      for (const auto& entry : *this)
         sum += entryCount(entry);
      slot.store(sum, std::memory_order_relaxed);
      return sum;
   }

   void reserve(size_t) {}
   void resize(size_t) {}

   /// Adopt the chain of another list. A referencing node holds exactly one chain per parent element, so
   /// there is nothing to splice -- taking over the head is what "merging" a chain means.
   void merge(const ChainList& other) {
      assert(chain == nullptr);
      chain = other.chain;
   }

   /// The hashtable is not stored: walking a chain needs only its entries (lookupNext is static).
   [[gnu::always_inline]] inline iterator emplace_back(const HashtableType& /*ht*/, EntryPtr e) {
      assert(chain == nullptr);
      chain = e;
      return iterator(chain);
   }

   [[nodiscard]] iterator begin() { return iterator(chain); }
   [[nodiscard]] iterator end() { return iterator(nullptr); }
   [[nodiscard]] const_iterator begin() const { return const_iterator(chain); }
   [[nodiscard]] const_iterator end() const { return const_iterator(nullptr); }

   ElementType& operator[](size_t idx) {
      size_t s = 0;
      for (auto c = chain; c != nullptr; c = HashtableType::lookupNext(c))
         if (s == idx)
            return c->val;
      throw std::runtime_error("Index out of bounds");
   }

   bool operator==(const ChainList& other) const { return chain == other.chain; }
};