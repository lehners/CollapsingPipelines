#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/Config.hpp"
#include "factDB/infra/threading/ThreadLocal.hpp"
#include "tbb/concurrent_vector.h"
#include "tbb/enumerable_thread_specific.h"
#include <type_traits>
// ---------------------------------------------------------------------------------------------------
namespace factDB::infra::list {
// ---------------------------------------------------------------------------------------------------
template <typename VectorType>
struct TLSIteratorHelper {
   VectorType* my_vector;
   typename VectorType::size_type my_index;
   void* my_value;
};
// ---------------------------------------------------------------------------------------------------
template <typename T>
concept IsTBBThreadSpecific = requires {
   typename T::value_type;
   requires std::is_same_v<T, tbb::enumerable_thread_specific<typename T::value_type>>;
};
// ---------------------------------------------------------------------------------------------------
template <typename ListType, typename ElementType, bool isConst>
   requires IsTBBThreadSpecific<ListType>
struct TLSIterator {
   using value_type = std::conditional_t<isConst, const ElementType, ElementType>;
   using reference = value_type&;
   using IteratorTLSType = std::conditional_t<isConst, typename ListType::const_iterator, typename ListType::iterator>;
   using ListIteratorType = std::conditional_t<isConst, typename ListType::value_type::const_iterator, typename ListType::value_type::iterator>;
   using TLSHelperType = TLSIteratorHelper<::tbb::concurrent_vector<typename ListType::value_type>>;

   static_assert(sizeof(IteratorTLSType) == sizeof(TLSIteratorHelper<ListType>));

   IteratorTLSType iteratorTLS;
   ListIteratorType iteratorList;

   private:
   TLSHelperType* reinterpretIterator() { return reinterpret_cast<TLSHelperType*>(&iteratorTLS); }
   const TLSHelperType* reinterpretIterator() const { return reinterpret_cast<const TLSHelperType*>(&iteratorTLS); }

   public:
   // Pre-increment
   //
   // The step within a slot asks only the list iterator: building `iteratorTLS->end()` per element is expensive.
   TLSIterator& operator++() {
      if (isLast()) return *this;
      if (!(++iteratorList).isLast()) [[likely]]
         return *this;
      do { // skip empty TLS
         ++iteratorTLS;
      } while (!pastLastSlot() && iteratorTLS->empty());
      iteratorList = pastLastSlot() ? ListIteratorType{} : (iteratorTLS)->begin();
      return *this;
   }

   /// decrement the iterator
   TLSIterator& operator--() {
      not_implemented();
   }

   // Advances by `diff` elements, skipping empty per-thread slots (local() creates one without any insert), and may
   // stop exactly at end. Never dereference `iteratorTLS` without checking that it is not past the last slot.
   TLSIterator& operator+=(size_t diff) {
      while (!isLast()) {
         const size_t remainingSize = static_cast<size_t>((iteratorTLS)->end() - iteratorList);
         if (diff < remainingSize) {
            iteratorList += diff;
            return *this;
         }
         diff -= remainingSize;
         do { // skip empty TLS, same as operator++
            ++iteratorTLS;
         } while (!pastLastSlot() && (iteratorTLS)->empty());
         iteratorList = pastLastSlot() ? ListIteratorType{} : (iteratorTLS)->begin();
      }
      return *this; // landed exactly on end (or was already there)
   }

   TLSIterator operator+(const size_t diff) {
      auto other = *this;
      other += diff;
      return other;
   }

   /// compare two iterators for equality
   [[nodiscard]] bool operator==(const TLSIterator& other) const { return iteratorTLS == other.iteratorTLS && iteratorList == other.iteratorList; }
   /// compare two iterators for inequality
   [[nodiscard]] bool operator!=(const TLSIterator& other) const { return iteratorTLS != other.iteratorTLS || iteratorList != other.iteratorList; }

   /// Dereference
   [[nodiscard]] value_type& operator*() const {
      assert(!isLast());
      return *iteratorList;
   }
   /// Member access
   [[nodiscard]] value_type* operator->() const { return iteratorList.operator->(); }

   /// sets the iterator to the end
   void setEnd() { reinterpretIterator()->my_vector = nullptr; }
   /// points the iterator to the last element of the list?
   //
   // Decided by the iterator alone: an end state holds a value-initialized `iteratorList` or a null slot vector
   // (setEnd()). Do not compare with the slot count: tbb::concurrent_vector::size() lags while threads still create
   // their slots, so an element of a filled slot would look like the end.
   [[nodiscard]] bool isLast() const { return reinterpretIterator()->my_vector == nullptr || iteratorList == ListIteratorType{}; }

   private:
   /// the slot cursor is past the last per-thread slot; only meaningful once no thread creates slots anymore
   [[nodiscard]] bool pastLastSlot() const { return reinterpretIterator()->my_index == reinterpretIterator()->my_vector->size(); }

   public:
   static TLSIterator get_begin(std::conditional_t<isConst, const ListType, ListType>& list) {
      auto iterTLS = list.begin();
      while (iterTLS != list.end() && iterTLS->empty()) ++iterTLS;
      if (iterTLS == list.end())
         return {iterTLS, {}};
      else
         return {iterTLS, iterTLS->begin()};
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::infra::list
// ---------------------------------------------------------------------------------------------------