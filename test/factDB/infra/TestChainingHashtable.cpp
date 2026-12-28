// The hash tables behind the generated joins (ChainingHashTable, UnchainedHashTable), one typed suite for both: they
// must behave identically through the interface the generated code and ChainList use.
//
// The contract, as the generated code relies on it (CodegenExpanded.cpp's probe loop, ChainList, the view cursors):
// - lookup(hash) returns an entry whose stored hash equals `hash` (no key compare), or nullptr;
// - lookupNext(e) returns the next entry with e's hash *and* key, or nullptr; it is static (no table needed);
// - so lookup + lookupNext visit every entry of one (hash, key) exactly once, in an unspecified order;
// - entries do not move after finalize, so Entry* stay valid until the table is destroyed (also across a move).
// The tests compare exact multisets against a reference and never rely on an order the contract does not promise.
#include "factDB/infra/ChainingHashTable.hpp"
#include "factDB/infra/UnchainedHashTable.hpp"
#include "factDB/infra/list/ChainList.hpp"
#include "tbb/parallel_for.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <gtest/gtest.h>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace std;
// ---------------------------------------------------------------------------------------------------
template <template <typename, typename> class HT>
struct TableKind {
   template <typename K, typename V>
   using Table = HT<K, V>;
};
// ---------------------------------------------------------------------------------------------------
template <typename Kind>
class factDB_infra_HashTable : public ::testing::Test {};
// Both entry layouts of UnchainedHashTable (the flag as a member, or in bit 63 of the hash)
template <typename K, typename V>
using UnchainedMemberFlag = UnchainedHashTable<K, V, false>;
template <typename K, typename V>
using UnchainedHashFlag = UnchainedHashTable<K, V, true>;
using TableKinds = ::testing::Types<TableKind<ChainingHashTable>, TableKind<UnchainedMemberFlag>, TableKind<UnchainedHashFlag>>;
struct TableKindNames {
   template <typename T>
   static std::string GetName(int i) { return i == 0 ? "Chaining" : i == 1 ? "Unchained" :
                                                                             "UnchainedHashFlag"; }
};
TYPED_TEST_SUITE(factDB_infra_HashTable, TableKinds, TableKindNames);
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
/// A 64-bit mix, so the slot (the hash's top bits) is spread like a real hash's.
uint64_t mix(uint64_t x) {
   x ^= x >> 33;
   x *= 0xff51afd7ed558ccdull;
   x ^= x >> 33;
   x *= 0xc4ceb9fe1a85ec53ull;
   x ^= x >> 33;
   return x;
}
// ---------------------------------------------------------------------------------------------------
/// Every value reachable from `hash`: lookup, then lookupNext (the generated probe loop).
template <typename Table>
std::vector<int> probe(const Table& ht, uint64_t hash) {
   std::vector<int> result;
   for (auto cur = ht.lookup(hash); cur; cur = Table::lookupNext(cur))
      result.push_back(cur->val);
   std::sort(result.begin(), result.end());
   return result;
}
// ---------------------------------------------------------------------------------------------------
/// Finalizes single-threaded or in parallel.
template <typename Table>
void finalize(Table& ht, bool parallel) {
   if (parallel)
      ht.finalizeParallel();
   else
      ht.finalizeSingleThreaded();
}
// ---------------------------------------------------------------------------------------------------
/// A value that counts its live instances: every value must be destroyed exactly once, none may be lost.
struct Counted {
   static inline std::atomic<long> live{0};
   std::unique_ptr<int> payload; // move-only, and a moved-from value is visibly empty
   explicit Counted(int v) : payload(std::make_unique<int>(v)) { ++live; }
   Counted(Counted&& other) noexcept : payload(std::move(other.payload)) { ++live; }
   Counted& operator=(Counted&&) = default;
   ~Counted() { --live; }
};
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
// Basic tests.
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, ConstructEmpty) {
   typename TypeParam::template Table<int, int> ht;
   ASSERT_EQ(ht.size(), 0);
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, InsertContains) {
   typename TypeParam::template Table<int, int> ht;
   ASSERT_EQ(ht.size(), 0);
   ht.insert(123, 456, 456);

   ht.finalizeSingleThreaded();
   ASSERT_TRUE(ht.couldContain(123));
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, InsertContainsConst) {
   typename TypeParam::template Table<int, int> ht;
   const auto& constHt = ht;
   EXPECT_EQ(constHt.size(), 0);
   ht.insert(123, 456, 456);

   ht.finalizeSingleThreaded();
   EXPECT_TRUE(constHt.couldContain(123));
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, InsertLookup) {
   typename TypeParam::template Table<int, int> ht;
   EXPECT_EQ(ht.size(), 0);
   ht.insert(123, 234, 456);

   ht.finalizeSingleThreaded();
   EXPECT_EQ(ht.size(), 1);
   auto lookup = ht.lookup(123);
   ASSERT_NE(lookup, nullptr);
   EXPECT_EQ(lookup->key, 234);
   EXPECT_EQ(lookup->val, 456);
   EXPECT_EQ(ht.lookupNext(lookup), nullptr);
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, SubscriptInsert) {
   typename TypeParam::template Table<int, int> ht;

   ht.insert(123, 456, 568);
   ht.insert(234, 567, 567);
   ht.insert(234, 567, 789);

   ht.finalizeSingleThreaded();
   EXPECT_TRUE(ht.contains(123));
   EXPECT_TRUE(ht.contains(234));
   EXPECT_EQ(probe(ht, 234), (std::vector<int>{567, 789}));
   EXPECT_EQ(probe(ht, 123), (std::vector<int>{568}));
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, InsertMany) {
   typename TypeParam::template Table<int, int> ht;
   for (int i = 0; i < 1000; ++i) {
      uint64_t key = (i + 43) * 1327; // NOLINT
      ht.insert(key, i, int(i));
   }
   ht.finalizeSingleThreaded();
   EXPECT_EQ(ht.size(), 1000);
   for (int i = 0; i < 1000; ++i) {
      SCOPED_TRACE(i);
      int key = (i + 43) * 1327;
      ASSERT_TRUE(ht.contains(key));
      EXPECT_EQ(probe(ht, key), (std::vector<int>{i}));
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, Move) {
   using Table = typename TypeParam::template Table<int, int>;
   Table ht1;
   ht1.insert(123, 456, 456);
   ht1.insert(234, 567, 456);
   ht1.finalizeSingleThreaded();
   auto* before = ht1.lookup(123);

   // The moved-to table answers the same, and an Entry* taken before the move stays valid.
   Table ht2(std::move(ht1));
   EXPECT_TRUE(ht2.contains(123));
   EXPECT_TRUE(ht2.contains(234));
   EXPECT_EQ(ht2.lookup(123), before);
   EXPECT_EQ(before->val, 456);
   EXPECT_EQ(ht2.size(), 2);
}
// ---------------------------------------------------------------------------------------------------
// Edge cases and the parts of the contract the generated code relies on.
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, EmptyFinalized) {
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      typename TypeParam::template Table<int, int> ht;
      finalize(ht, parallel);
      EXPECT_EQ(ht.size(), 0);
      for (uint64_t hash : std::vector<uint64_t>{0ull, 1ull, 123ull, ~0ull, 1ull << 63, mix(7)}) {
         EXPECT_FALSE(ht.couldContain(hash));
         EXPECT_FALSE(ht.contains(hash));
         EXPECT_EQ(ht.lookup(hash), nullptr);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, FirstAndLastSlot) {
   // Hash 0 lands in slot 0, ~0 in the last slot: the directory's two borders.
   typename TypeParam::template Table<int, int> ht;
   ht.insert(0, 1, 10);
   ht.insert(~0ull, 2, 20);
   ht.insert(~0ull, 2, 21);
   ht.insert(1ull << 63, 3, 30);
   ht.finalizeSingleThreaded();
   EXPECT_EQ(probe(ht, 0), (std::vector<int>{10}));
   EXPECT_EQ(probe(ht, ~0ull), (std::vector<int>{20, 21}));
   EXPECT_EQ(probe(ht, 1ull << 63), (std::vector<int>{30}));
   EXPECT_EQ(ht.lookup(1), nullptr);
   EXPECT_EQ(ht.lookup(~0ull - 1), nullptr);
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, MissInNonEmptySlot) {
   // A hash whose slot holds other hashes: couldContain may say yes, but lookup must miss.
   typename TypeParam::template Table<int, int> ht;
   ht.insert(1000, 1, 1);
   ht.finalizeSingleThreaded();
   ASSERT_TRUE(ht.couldContain(1001)); // same slot: 16 slots, slot = hash >> 60
   EXPECT_EQ(ht.lookup(1001), nullptr);
   EXPECT_FALSE(ht.contains(1001));
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, SameSlotDifferentHashes) {
   // Many distinct hashes in one slot (equal top bits): each lookup finds its own entries, lookupNext never crosses
   // into another hash's entries, and the entries of one hash are inserted interleaved with the others.
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      typename TypeParam::template Table<int, int> ht;
      const uint64_t top = 0xabcull << 52;
      for (int round = 0; round < 3; ++round)
         for (int h = 0; h < 2000; ++h)
            ht.insert(top | static_cast<uint64_t>(h), h, h * 10 + round);
      finalize(ht, parallel);
      EXPECT_EQ(ht.size(), 6000);
      for (int h = 0; h < 2000; ++h) {
         SCOPED_TRACE(h);
         ASSERT_EQ(probe(ht, top | static_cast<uint64_t>(h)), (std::vector<int>{h * 10, h * 10 + 1, h * 10 + 2}));
      }
      EXPECT_EQ(ht.lookup(top | 5000), nullptr);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, SameHashDifferentKeys) {
   // A full 64-bit hash collision between keys: lookup returns one of the colliding entries (by hash only), and
   // lookupNext from there stays within that entry's key -- so each key's group is reachable from its own entries.
   typename TypeParam::template Table<int, int> ht;
   ht.insert(77, 1, 100);
   ht.insert(77, 2, 200);
   ht.insert(77, 1, 101);
   ht.insert(77, 2, 201);
   ht.insert(77, 1, 102);
   ht.finalizeSingleThreaded();

   auto* first = ht.lookup(77);
   ASSERT_NE(first, nullptr);
   std::multiset<int> seen;
   for (auto* e = first; e; e = ht.lookupNext(e)) {
      EXPECT_EQ(e->key, first->key);
      seen.insert(e->val);
   }
   const std::multiset<int> key1{100, 101, 102}, key2{200, 201};
   EXPECT_EQ(seen, first->key == 1 ? key1 : key2);
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, LongDuplicateChain) {
   // One key with many entries (a long chain): every entry exactly once.
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      typename TypeParam::template Table<int, int> ht;
      std::vector<int> expected;
      for (int i = 0; i < 50000; ++i) {
         ht.insert(mix(1), 42, int(i));
         expected.push_back(i);
         if (i % 7 == 0) ht.insert(mix(2), 43, -i); // another key in between
      }
      finalize(ht, parallel);
      EXPECT_EQ(probe(ht, mix(1)), expected);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, RandomAgainstReference) {
   // Random keys with skewed multiplicities, inserted from many threads into thread-local containers (the generated
   // build's path), finalized single-threaded and in parallel: every (hash, key) group equals the reference exactly.
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      using Table = typename TypeParam::template Table<int, int>;
      Table ht;
      std::mt19937_64 gen(parallel ? 2 : 1);
      std::vector<std::pair<int, int>> rows; // (key, value)
      for (int i = 0; i < 200000; ++i) {
         int key = static_cast<int>(gen() % 3000);
         if (gen() % 4 == 0) key = static_cast<int>(gen() % 30); // a few heavy keys
         rows.emplace_back(key, i);
      }
      tbb::parallel_for(tbb::blocked_range<size_t>(0, rows.size(), 1000), [&](const auto& range) {
         auto& local = ht.localEntries();
         for (size_t i = range.begin(); i != range.end(); ++i)
            ht.insert(mix(rows[i].first), rows[i].first, int(rows[i].second), local);
      });
      finalize(ht, parallel);
      EXPECT_EQ(ht.size(), rows.size());

      std::map<int, std::vector<int>> reference;
      for (auto [key, value] : rows)
         reference[key].push_back(value);
      size_t visited = 0;
      for (auto& [key, values] : reference) {
         SCOPED_TRACE(key);
         ASSERT_TRUE(ht.couldContain(mix(key)));
         auto got = probe(ht, mix(key));
         ASSERT_EQ(got, values);
         visited += got.size();
      }
      EXPECT_EQ(visited, rows.size());
      for (int key = 3000; key < 4000; ++key)
         EXPECT_EQ(ht.lookup(mix(key)), nullptr);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, AroundPartitionThreshold) {
   // UnchainedHashTable collects a thread's first 4096 entries in one container and switches to per-partition ones
   // after that: one thread with exactly that many entries, one more, and twice as many.
   for (int count : {4095, 4096, 4097, 8193}) {
      for (bool parallel : {false, true}) {
         SCOPED_TRACE(count);
         SCOPED_TRACE(parallel);
         typename TypeParam::template Table<int, int> ht;
         for (int i = 0; i < count; ++i)
            ht.insert(mix(i % 1000), i % 1000, int(i));
         finalize(ht, parallel);
         ASSERT_EQ(ht.size(), static_cast<size_t>(count));
         size_t visited = 0;
         for (int k = 0; k < 1000; ++k) {
            std::vector<int> expected;
            for (int i = k; i < count; i += 1000)
               expected.push_back(i);
            auto got = probe(ht, mix(k));
            ASSERT_EQ(got, expected);
            visited += got.size();
         }
         EXPECT_EQ(visited, static_cast<size_t>(count));
      }
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, MixedPartitionedAndFlatThreads) {
   // One thread past the partition threshold, two threads with a few entries each (their entries must be partitioned at
   // finalize), keys shared between the threads.
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      typename TypeParam::template Table<int, int> ht;
      for (int i = 0; i < 10000; ++i)
         ht.insert(mix(i % 500), i % 500, int(i));
      auto few = [&](int first) {
         auto& local = ht.localEntries();
         for (int i = first; i < first + 7; ++i)
            ht.insert(mix(i % 500), i % 500, int(i), local);
      };
      std::thread a(few, 10000), b(few, 20000);
      a.join();
      b.join();
      finalize(ht, parallel);
      EXPECT_EQ(ht.size(), 10014);
      std::map<int, std::vector<int>> reference;
      for (int i = 0; i < 10000; ++i)
         reference[i % 500].push_back(i);
      for (int first : {10000, 20000})
         for (int i = first; i < first + 7; ++i)
            reference[i % 500].push_back(i);
      for (auto& [key, values] : reference) {
         SCOPED_TRACE(key);
         std::sort(values.begin(), values.end());
         ASSERT_EQ(probe(ht, mix(key)), values);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, LargeMixedThreads) {
   // Above the serial build limit, with threads below and above the partition threshold, so finalize has to combine
   // unpartitioned and partitioned entries in the parallel build.
   for (bool parallel : {false, true}) {
      SCOPED_TRACE(parallel);
      typename TypeParam::template Table<int, int> ht;
      std::vector<std::thread> threads;
      std::vector<int> sizes = {9000, 9000, 9000, 9000, 4096, 4097, 100, 7, 1};
      int first = 0;
      std::map<int, std::vector<int>> reference;
      for (int sz : sizes) {
         for (int i = first; i < first + sz; ++i)
            reference[i % 3000].push_back(i);
         threads.emplace_back([&ht, first, sz] {
            auto& local = ht.localEntries();
            for (int i = first; i < first + sz; ++i)
               ht.insert(mix(i % 3000), i % 3000, int(i), local);
         });
         first += sz;
      }
      for (auto& t : threads)
         t.join();
      finalize(ht, parallel);
      EXPECT_EQ(ht.size(), static_cast<size_t>(first));
      for (auto& [key, values] : reference) {
         SCOPED_TRACE(key);
         std::sort(values.begin(), values.end());
         ASSERT_EQ(probe(ht, mix(key)), values);
      }
      for (int key = 3000; key < 3100; ++key)
         EXPECT_EQ(ht.lookup(mix(key)), nullptr);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, ConstLookupNext) {
   typename TypeParam::template Table<int, int> ht;
   ht.insert(5, 1, 1);
   ht.insert(5, 1, 2);
   ht.finalizeSingleThreaded();
   const auto& constHt = ht;
   const auto* e = constHt.lookup(5);
   ASSERT_NE(e, nullptr);
   const auto* next = std::remove_reference_t<decltype(constHt)>::lookupNext(e);
   ASSERT_NE(next, nullptr);
   EXPECT_EQ(std::remove_reference_t<decltype(constHt)>::lookupNext(next), nullptr);
   EXPECT_EQ(std::set<int>({e->val, next->val}), std::set<int>({1, 2}));
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, MoveOnlyValuesDestroyedOnce) {
   // Values are moved (never copied) into the table and, for the unchained table, once more at finalize: each must
   // keep its payload, and every value must be destroyed exactly once when the table goes.
   ASSERT_EQ(Counted::live.load(), 0);
   for (int count : {10000, 50000})
      for (bool parallel : {false, true}) {
         SCOPED_TRACE(parallel);
         SCOPED_TRACE(count);
         {
            typename TypeParam::template Table<int, Counted> ht;
            for (int i = 0; i < count; ++i)
               ht.insert(mix(i % 1000), i % 1000, Counted(i));
            finalize(ht, parallel);
            EXPECT_EQ(Counted::live.load(), count);
            for (int k = 0; k < 1000; ++k) {
               std::vector<int> got;
               for (auto* e = ht.lookup(mix(k)); e; e = ht.lookupNext(e)) {
                  ASSERT_TRUE(e->val.payload);
                  got.push_back(*e->val.payload);
               }
               std::sort(got.begin(), got.end());
               std::vector<int> expected;
               for (int i = k; i < count; i += 1000)
                  expected.push_back(i);
               ASSERT_EQ(got, expected);
            }
         }
         EXPECT_EQ(Counted::live.load(), 0);
      }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, StringKeysAndValues) {
   // Non-trivial key and value types.
   typename TypeParam::template Table<std::string, std::string> ht;
   for (int i = 0; i < 500; ++i)
      ht.insert(mix(i % 50), "key" + std::to_string(i % 50), "value" + std::to_string(i));
   ht.finalizeParallel();
   for (int k = 0; k < 50; ++k) {
      std::set<std::string> got;
      for (auto* e = ht.lookup(mix(k)); e; e = ht.lookupNext(e)) {
         EXPECT_EQ(e->key, "key" + std::to_string(k));
         got.insert(e->val);
      }
      std::set<std::string> expected;
      for (int i = k; i < 500; i += 50)
         expected.insert("value" + std::to_string(i));
      EXPECT_EQ(got, expected);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, EntriesStableAfterFinalize) {
   // An Entry* taken after finalize stays valid and keeps pointing at the same value (generated trees store them).
   typename TypeParam::template Table<int, int> ht;
   for (int i = 0; i < 20000; ++i)
      ht.insert(mix(i), i, int(i));
   ht.finalizeParallel();
   std::vector<const void*> ptrs;
   for (int i = 0; i < 20000; ++i)
      ptrs.push_back(ht.lookup(mix(i)));
   for (int i = 0; i < 20000; ++i) {
      ASSERT_EQ(ht.lookup(mix(i)), ptrs[i]);
      ASSERT_EQ(ht.lookup(mix(i))->val, i);
   }
}
// ---------------------------------------------------------------------------------------------------
TYPED_TEST(factDB_infra_HashTable, ChainListOverTable) {
   // ChainList (a LAZY tree's chain reference) walks exactly the lookup + lookupNext entries.
   using Table = typename TypeParam::template Table<int, int>;
   Table ht;
   for (int i = 0; i < 1000; ++i)
      ht.insert(mix(i % 10), i % 10, int(i));
   ht.finalizeSingleThreaded();
   for (int k = 0; k < 10; ++k) {
      ChainList<Table> list;
      list.emplace_back(ht, ht.lookup(mix(k)));
      EXPECT_EQ(list.size(), 100);
      std::vector<int> got;
      for (int v : list)
         got.push_back(v);
      std::sort(got.begin(), got.end());
      EXPECT_EQ(got, probe(ht, mix(k)));
   }
}
// ---------------------------------------------------------------------------------------------------
// ---------------------------------------------------------------------------------------------------
// UnchainedHashTable with an expected entry count (from build level 11 on it picks the partition count from it).
// The count is only a hint: right, far too low, far too high, zero and unknown must all give the same table.
template <bool HashFlag>
void expectedEntriesCase() {
   const int total = 9000 * 4 + 4097 + 100 + 7 + 1;
   for (size_t expected : {size_t(total), size_t{1}, size_t{0}, size_t{1} << 30, ~size_t{0}})
      for (bool parallel : {false, true}) {
         SCOPED_TRACE(std::to_string(expected) + (parallel ? " parallel" : " serial"));
         UnchainedHashTable<int, int, HashFlag> ht(expected);
         std::vector<std::thread> threads;
         std::vector<int> sizes = {9000, 9000, 9000, 9000, 4097, 100, 7, 1};
         int first = 0;
         std::map<int, std::vector<int>> reference;
         for (int sz : sizes) {
            for (int i = first; i < first + sz; ++i)
               reference[i % 3000].push_back(i);
            threads.emplace_back([&ht, first, sz] {
               auto& local = ht.localEntries();
               for (int i = first; i < first + sz; ++i)
                  ht.insert(mix(i % 3000), i % 3000, int(i), local);
            });
            first += sz;
         }
         for (auto& t : threads)
            t.join();
         finalize(ht, parallel);
         ASSERT_EQ(ht.size(), static_cast<size_t>(total));
         for (auto& [key, values] : reference) {
            std::sort(values.begin(), values.end());
            ASSERT_EQ(probe(ht, mix(key)), values);
         }
         for (int key = 3000; key < 3100; ++key)
            EXPECT_EQ(ht.lookup(mix(key)), nullptr);
         // also after a move
         UnchainedHashTable<int, int, HashFlag> moved(std::move(ht));
         ASSERT_EQ(probe(moved, mix(7)), reference[7]);
      }
}
TEST(factDB_infra_UnchainedHashTable, ExpectedEntries) { expectedEntriesCase<false>(); }
TEST(factDB_infra_UnchainedHashTable, ExpectedEntriesHashFlag) { expectedEntriesCase<true>(); }
