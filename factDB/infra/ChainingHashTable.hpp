#ifndef H_FACTDB_CHAININGHASHTABLE_HPP
#define H_FACTDB_CHAININGHASHTABLE_HPP

#include "factDB/infra/QueryCounters.hpp"
#include "factDB/infra/alloc/TraceAllocations.hpp"
#include "factDB/infra/list/FastDeque.hpp"
#include "factDB/infra/threading/ThreadLocal.hpp"
#include "factDB/infra/threading/ThreadPool.hpp"
#include "factDB/infra/util/IntegerOperations.hpp"
#include "factDB/util/Perfetto.hpp"
#include "tbb/enumerable_thread_specific.h"
#include "tbb/parallel_for_each.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <ostream>
#include <vector>
// ---------------------------------------------------------------------------------------------------
#define USE_POOL 0
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
class ChainingHashTable {
   public:
   using ValueType = V;

   struct Entry {
      private:
      uint64_t hash = 0;
      Entry* next = nullptr;

      public:
      K key;
      V val;
      friend class ChainingHashTable;

      Entry(uint64_t h, K&& k, V&& v) : hash(h), key(std::move(k)), val(std::move(v)) {}
   };

   // at the beginning, the table is empty. The index is created after calling finalize.
   private:
   // FastDeque, not std::vector: growing never moves the (possibly large) entries. Entries are reached through `next`
   // links and the directory, never by index, so finalize() links each thread's container separately.
   using EntryContainer = infra::list::FastDeque<Entry>;
#if USE_POOL
   factDB::OwningThreadLocal<EntryContainer> entries;
#else
   tbb::enumerable_thread_specific<EntryContainer> entries;
#endif
   Entry** hashtable = nullptr;
   uint32_t hashTableShift;
   size_t sizeVal = 0;

   size_t chunkSize() const { return 1ull << (64 - hashTableShift); }

   /// Calls `f(container)` for every thread's entry container; `Self` is the (const) table.
   template <typename Self, typename F>
   static void forEachEntryContainer(Self& self, F&& f) {
#if USE_POOL
      self.entries.doForEachThreadState([&](auto& container) {
         f(container);
         return true;
      });
#else
      for (auto& container : self.entries)
         f(container);
#endif
   }

   public:
   ChainingHashTable() = default;
   ~ChainingHashTable() noexcept;
   ChainingHashTable(ChainingHashTable&) = delete;
   ChainingHashTable(ChainingHashTable&&) noexcept;

   ChainingHashTable& operator=(const ChainingHashTable&) = delete;
   ChainingHashTable& operator=(ChainingHashTable&&) noexcept = default;

   EntryContainer& localEntries() { return entries.local(); }

   // insert an element into the hashtable, only collects the element, the index is built afterward with finalize (see below).
   void insert(uint64_t hash, K key, V&& val) noexcept;
   void insert(uint64_t hash, K key, V&& val, EntryContainer& local) noexcept;
   [[nodiscard]] bool couldContain(uint64_t hash) const noexcept;
   [[nodiscard]] bool contains(uint64_t hash) const noexcept;
   [[nodiscard]] Entry* lookup(uint64_t hash) const noexcept;
   /// The next entry of `ptr`'s chain with the same hash and key. Reads only the entries, so it needs no table.
   [[nodiscard]] static Entry* lookupNext(Entry* ptr) noexcept;
   [[nodiscard]] static const Entry* lookupNext(const Entry* ptr) noexcept;
   [[nodiscard]] size_t size() const { return sizeVal; };

   [[nodiscard]] const Entry* lookup(uint64_t hash, std::tuple<size_t, size_t, size_t, size_t>& stats) const noexcept;
   void genStatistics(std::ostream& ostream) const noexcept;

   // build the hashtable
   template <bool parallel>
   void finalize();
   void finalizeParallel() { return finalize<true>(); };
   void finalizeSingleThreaded() { return finalize<false>(); };

   /// finalize(), then keeps one entry per key in each chain, for bottom inserts whose elements with equal key share one
   /// lower list (codegen.factorized.shareBottomInsertLists). Calls `bind(val, head)` per entry in chain order: `head`
   /// is nullptr for the key's first entry (its element gets its own list), else that entry's value (share its list).
   /// The other entries stay stored (size() counts them) but are unreachable.
   template <bool parallel, typename Bind>
   void finalizeGrouped(Bind&& bind);
   template <typename Bind>
   void finalizeGroupedParallel(Bind&& bind) { finalizeGrouped<true>(std::forward<Bind>(bind)); }
   template <typename Bind>
   void finalizeGroupedSingleThreaded(Bind&& bind) { finalizeGrouped<false>(std::forward<Bind>(bind)); }

   static std::string getEntryStructName();
};
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
inline uint32_t getHashTableShift(uint64_t elementCount)
// compute the shift for a given size
{
   const uint64_t absolute_min_size = 16;
   uint64_t minSize = std::max(elementCount + (elementCount / 8), absolute_min_size);
   unsigned minSizeLog2 = 64 - IntegerOperations<uint64_t>::clz(minSize);
   minSizeLog2 += ((1ull << minSizeLog2) < minSize);

   return minSizeLog2;
}
// ---------------------------------------------------------------------------------------------------
static inline bool mightHaveHit(const void* entry, [[maybe_unused]] uint64_t hash) noexcept
// Do we potentially have a hit in the list?
{
   return (!!entry);
}
// ---------------------------------------------------------------------------------------------------
static inline uint64_t computeSlot(uint64_t hash, uint64_t hashTableShift) noexcept
// Compute the hash table slot
{
   return (hash >> hashTableShift);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
ChainingHashTable<K, V>::~ChainingHashTable() noexcept {
   if (!!hashtable) {
      free(hashtable);
      hashtable = nullptr;
   }
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
ChainingHashTable<K, V>::ChainingHashTable(ChainingHashTable&& other) noexcept
   : entries(std::move(other.entries)), hashtable(other.hashtable), hashTableShift(other.hashTableShift), sizeVal(other.sizeVal) {
   other.hashtable = nullptr;
}

template <typename K, typename V>
void ChainingHashTable<K, V>::insert(uint64_t hash, K key, V&& val) noexcept {
   auto& localEntries = entries.local();
   localEntries.emplace_back(hash, std::move(key), std::move(val));
   ++std::atomic_ref(sizeVal);
}

template <typename K, typename V>
void ChainingHashTable<K, V>::insert(uint64_t hash, K key, V&& val, EntryContainer& localEntries) noexcept {
   localEntries.emplace_back(hash, std::move(key), std::move(val));
}

template <typename K, typename V>
template <bool parallel>
void ChainingHashTable<K, V>::finalize() {
   sizeVal = 0;
   forEachEntryContainer(*this, [&](EntryContainer& container) { sizeVal += container.size(); });
   hashTableShift = 64 - getHashTableShift(size());
   hashtable = reinterpret_cast<Entry**>(TraceAllocations::calloc(1ull << (64 - hashTableShift), sizeof(Entry*)));

   Entry** hashtablePtr = hashtable;
   uint32_t hashTableShiftLocal = hashTableShift;

   auto processEntry = [hashtablePtr, hashTableShiftLocal](auto& entryIter, size_t& idx, size_t limit) {
      auto slot = computeSlot(entryIter->hash, hashTableShiftLocal);

      assert(entryIter->next == nullptr);
      auto last = entryIter;
      const auto hash = entryIter->hash;
      while (idx + 1 != limit) {
         auto next = last;
         ++next;
         if (next->hash != hash) {
            __builtin_prefetch(hashtablePtr + computeSlot(next->hash, hashTableShiftLocal)); // prefetch slot for next step
            break;
         }
         last->next = &(*next);
         last = next;
         ++idx;
      }

      auto atomicSlot = std::atomic_ref(hashtablePtr[slot]);
      last->next = atomicSlot.exchange(&*entryIter);
      entryIter = last;
   };

   // links the entries [idx, limit) of one thread's container
   auto processRange = [&](EntryContainer& container, size_t idx, size_t limit) {
      for (auto elem = container.begin() + idx; idx != limit; ++idx, ++elem) {
         processEntry(elem, idx, limit);
      }
   };

   if constexpr (parallel) {
      // every thread's container in parallel, each in blocks of 500 entries
#if USE_POOL
      entries.doForEachThreadState([&](EntryContainer& container) {
         if (!container.empty())
            ThreadPool::getPool().parallelFor(BlockedRange(0, container.size(), 500), [&](BlockedRange range) { processRange(container, range.begin(), range.end()); });
         return true;
      });
#else
      tbb::parallel_for_each(entries.begin(), entries.end(), [&](EntryContainer& container) {
         tbb::parallel_for(tbb::blocked_range<size_t>(0, container.size(), 500), [&](auto& range) { processRange(container, range.begin(), range.end()); });
      });
#endif
   } else {
      forEachEntryContainer(*this, [&](EntryContainer& container) { processRange(container, 0, container.size()); });
   }
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
template <bool parallel, typename Bind>
void ChainingHashTable<K, V>::finalizeGrouped(Bind&& bind) {
   finalize<parallel>();
   // A key's entries all sit in one chain, so grouping is per slot and the slots are independent. A chain holds few
   // distinct keys, so its heads are searched linearly; an index would cost an allocation per key.
   auto groupSlots = [&](size_t begin, size_t end) {
      std::vector<Entry*> heads; // the first entry of each key in the current chain, in chain order
      for (size_t slot = begin; slot != end; ++slot) {
         heads.clear();
         Entry* last = nullptr; // the last entry kept in the chain
         for (Entry* e = hashtable[slot]; e != nullptr; e = e->next) {
            auto head = std::find_if(heads.begin(), heads.end(), [e](const Entry* h) { return h->hash == e->hash && h->key == e->key; });
            if (head != heads.end()) {
               bind(e->val, static_cast<const V*>(&(*head)->val)); // dropped from the chain
               continue;
            }
            bind(e->val, static_cast<const V*>(nullptr));
            heads.push_back(e);
            // Relink in place: only entries already visited are rewritten.
            if (last == nullptr)
               hashtable[slot] = e;
            else
               last->next = e;
            last = e;
         }
         if (last != nullptr)
            last->next = nullptr;
      }
   };
   if constexpr (parallel) {
      tbb::parallel_for(tbb::blocked_range<size_t>(0, chunkSize(), 1024), [&](const tbb::blocked_range<size_t>& range) { groupSlots(range.begin(), range.end()); });
   } else {
      groupSlots(0, chunkSize());
   }
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
bool ChainingHashTable<K, V>::couldContain(uint64_t hash) const noexcept {
   auto slot = computeSlot(hash, hashTableShift);
   assert(slot < chunkSize());
   return mightHaveHit(hashtable[slot], hash);
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
bool ChainingHashTable<K, V>::contains(uint64_t hash) const noexcept {
   return (!!lookup(hash));
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
typename ChainingHashTable<K, V>::Entry* ChainingHashTable<K, V>::lookup(uint64_t hash) const noexcept {
   auto slot = computeSlot(hash, hashTableShift);
   assert(slot < chunkSize());
   auto current = hashtable[slot];
#ifdef FACTDB_QUERY_COUNTERS
   // Instrumented build only (QueryCounters.hpp): the same search, counting the entries it passes.
   size_t hops = 0;
   if (mightHaveHit(current, hash)) {
      do {
         if (current->hash == hash) {
            FACTDB_COUNT_LOOKUP(hops);
            return current;
         }
         current = current->next;
         ++hops;
      } while (current);
   }
   FACTDB_COUNT_LOOKUP(hops);
#else
   if (mightHaveHit(current, hash)) {
      do {
         if (current->hash == hash)
            return current;
         current = current->next;
      } while (current);
   }
#endif
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V>
typename ChainingHashTable<K, V>::Entry* ChainingHashTable<K, V>::lookupNext(ChainingHashTable<K, V>::Entry* current) noexcept {
   assert(current);
#ifdef FACTDB_QUERY_COUNTERS
   // Instrumented build only (QueryCounters.hpp): one visit of `current`, plus the entries passed to the next match.
   const void* visited = current;
   size_t hops = 1;
   auto hash = current->hash;
   auto firstKey = current->key;
   current = current->next;
   while (current) {
      if (current->hash == hash && current->key == firstKey) {
         FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
         return current;
      }
      current = current->next;
      ++hops;
   }
   FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
   return nullptr;
#else
   auto hash = current->hash;
   auto firstKey = current->key;
   current = current->next;
   while (current) {
      if (current->hash == hash && current->key == firstKey)
         return current;
      current = current->next;
   }
   return nullptr;
#endif
}

#if 0
template <typename K, typename V>
const util::TypedTaggedPointer<typename ChainingHashTable<K, V>::Entry> ChainingHashTable<K, V>::lookupTagged(uint64_t hash) const noexcept {
   auto slot = computeSlot(hash, hashTableShift);
   assert(slot < chunkSize());
   auto current = util::TypedTaggedPointer<ChainingHashTable::Entry>::fromRawPtr(hashtable[slot]);
   if (mightHaveHit(current.getPointer(), hash)) {
      auto* curPtr = current.getPointer();
      auto curSize = current.getTag();
      do {
         if (curPtr->hash == hash)
            return util::TypedTaggedPointer<Entry>(curPtr, curSize);
         curPtr = curPtr->next;
         --curSize;
      } while (curPtr);
   }
   return util::TypedTaggedPointer<Entry>(nullptr, 0);
}
#endif

template <typename K, typename V>
const typename ChainingHashTable<K, V>::Entry* ChainingHashTable<K, V>::lookup(uint64_t hash, std::tuple<size_t, size_t, size_t, size_t>& stats) const noexcept {
   auto slot = computeSlot(hash, hashTableShift);
   assert(slot < chunkSize());
   auto current = hashtable[slot];
   size_t chain_length = 0;
   if (mightHaveHit(current, hash)) {
      do {
         chain_length++;
         if (current->hash == hash) {
            std::atomic_ref(std::get<0>(stats)) += chain_length;
            std::atomic_ref(std::get<2>(stats))++;
            return current;
         }
         current = current->next;
      } while (current);
   }
   std::atomic_ref(std::get<1>(stats)) += chain_length;
   std::atomic_ref(std::get<3>(stats))++;
   return nullptr;
}

template <typename K, typename V>
const typename ChainingHashTable<K, V>::Entry* ChainingHashTable<K, V>::lookupNext(const ChainingHashTable<K, V>::Entry* current) noexcept {
   assert(current);
#ifdef FACTDB_QUERY_COUNTERS
   // Instrumented build only (QueryCounters.hpp): one visit of `current`, plus the entries passed to the next match.
   const void* visited = current;
   size_t hops = 1;
   auto hash = current->hash;
   auto firstKey = current->key;
   current = current->next;
   while (current) {
      if (current->hash == hash && current->key == firstKey) {
         FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
         return current;
      }
      current = current->next;
      ++hops;
   }
   FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
   return nullptr;
#else
   auto hash = current->hash;
   auto firstKey = current->key;
   current = current->next;
   while (current) {
      if (current->hash == hash && current->key == firstKey)
         return current;
      current = current->next;
   }
   return nullptr;
#endif
}

template <typename K, typename V>
void ChainingHashTable<K, V>::genStatistics(std::ostream& ostream) const noexcept {
   if (hashtable == nullptr) {
      ostream << "No hashtable built so far." << std::endl;
      return;
   }
   size_t min_chain = std::numeric_limits<size_t>::max(), max_chain = 0, total_chain_length = 0, count_not_empty = 0, longChains = 0;
   std::vector<size_t> historgram;
   historgram.resize(300, 0);
   for (Entry** c = hashtable; c != hashtable + chunkSize(); ++c) {
      size_t cur_chain = 0;
      Entry* cur_entry = *c;
      while (!!cur_entry) {
         cur_chain++;

         if (cur_chain == 100) {
            longChains++;
         }
         cur_entry = cur_entry->next;
      }

      if (cur_chain < historgram.size())
         ++historgram.back();

      min_chain = std::min(min_chain, cur_chain);
      max_chain = std::max(max_chain, cur_chain);
      total_chain_length += cur_chain;
      count_not_empty += cur_chain ? 1 : 0;
   }
#if 0
   std::cout << std::endl;
   for (auto& i : historgram)
      std::cout << i << ",";
   std::cout << std::endl;
#endif

   assert(total_chain_length == sizeVal);
   ostream << "htStats: [chunks: " << chunkSize()
           << ", min: " << min_chain
           << ", max: " << max_chain
           << ", total: " << total_chain_length
           << ", avg: " << total_chain_length * 1. / chunkSize() // NOLINT
           << ", non-empty: " << count_not_empty
           << ", avg n-e: " << total_chain_length * 1. / count_not_empty // NOLINT
           << ", long-chains: " << longChains << "]"
           << std::endl;
}

} // namespace factDB

#undef USE_POOL
#endif // H_FACTDB_CHAININGHASHTABLE_HPP
