#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/QueryCounters.hpp"
#include "factDB/infra/alloc/TraceAllocations.hpp"
#include "factDB/infra/list/FastDeque.hpp"
#include "factDB/infra/util/IntegerOperations.hpp"
#include "tbb/blocked_range.h"
#include "tbb/enumerable_thread_specific.h"
#include "tbb/parallel_for.h"
#include "tbb/parallel_for_each.h"
#include "tbb/task_arena.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <sys/mman.h>
#include <unistd.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
namespace unchained_build {
// ---------------------------------------------------------------------------------------------------
/// Build techniques after Umbra's BuildHashTableOperator, cumulative, selected per process by the environment variable
/// FACTDB_UHT_BUILD (unset: level 11; 0: the plain slab build). DOP = the TBB arena's max concurrency.
///   >= 1: 1 MiB collector blocks come from a process-wide pool and go back to it
///   >= 2: a thread collects its first flatLimit() entries unpartitioned in growing chunks (4 KiB doubling to
///         64 KiB); a table of at most smallTableLimit() entries is built in one serial pass without partitions,
///         a larger one first moves the unpartitioned entries into the partitions
///   >= 3: directory and entries in one allocation, entries not zeroed, the directory zeroed per build task
///   >= 4: count and scatter process four entries at a time (loads first, then the directory updates)
///   >= 5: above the small limit, P build tasks, each building a contiguous range of partitions; P is n / 512
///         (FACTDB_UHT_TASKSIZE) rounded up to a power of two, between 2 and the partition count. At exactly 5 every
///         task reads the unpartitioned entries in place, filtered by partition, with P lowered while
///         P * unpartitioned entries > 8M (still above: they are moved as in level 2)
///   >= 6: instead, each thread first sorts its unpartitioned entries by partition into one buffer (counting sort),
///         and a task reads per thread the contiguous range of its partitions
///   7, 8: for at least FACTDB_UHT_RELEASE_BYTES (32 MiB) of entries, a build task returns the pages of its collected
///         chunks (MADV_DONTNEED) right after scattering them, to lower the peak resident memory
///   8:    directory + entries of at least FACTDB_UHT_HUGE_BYTES (32 MiB) come from mmap, 2 MiB aligned, with
///         MADV_HUGEPAGE. Levels 9+ build on 6, without the page release and huge pages of 7 and 8.
///   >= 9: 2^FACTDB_UHT_PBITS partitions (default 10) instead of 128, so a partition is about cache-sized; its
///         chunks grow from FACTDB_UHT_CHUNK0 bytes (default 512) by doubling to the usual 8 KiB
///   >= 10 (HashFlag only): no mark pass: the prefix sum stores each slot's end, flagged if the slot is non-empty;
///         the scatter fills a slot from its end down and the first entry placed (last in memory) takes the flag
///   >= 11: the partition count is chosen per table from the expected entries, see partitionBitsFor()
/// Template argument HashFlag (default true; false with the macro FACTDB_UHT_MEMBERFLAG): no `lastInSlot` member;
/// the slot's last entry is flagged in bit 63 of its stored hash. Bit 63 is part of every slot index (>= 16 slots),
/// so all entries of a slot share it with the probe hash, and comparing the low 63 bits is the exact hash compare.
inline unsigned level() {
   static const unsigned value = [] {
      const char* s = std::getenv("FACTDB_UHT_BUILD");
      return s ? static_cast<unsigned>(std::strtoul(s, nullptr, 10)) : 11u;
   }();
   return value;
}
/// Partitions of the collected entries: log2, 7 below level 9, FACTDB_UHT_PBITS (default 10, 1..12) from level 9 on.
inline constexpr unsigned maxPartitionBits = 12;
inline unsigned partitionBits() {
   static const unsigned value = [] {
      if (level() < 9) return 7u;
      const char* s = std::getenv("FACTDB_UHT_PBITS");
      unsigned b = s ? static_cast<unsigned>(std::strtoul(s, nullptr, 10)) : 10u;
      return std::clamp(b, 1u, maxPartitionBits);
   }();
   return value;
}
/// Level >= 11, from the optimizer's count of build-side tuples: 2 partitions up to smallTableLimit(), else enough for
/// max(expected / FACTDB_UHT_PART_ENTRIES, min(expected / 512, FACTDB_UHT_TASKS_PER_THREAD (2) * DOP)), as a power of
/// two, at most 2^partitionBits(). PART_ENTRIES defaults to L2 bytes / 64 (7680 if unknown). Below level 11 or with
/// no expected count: partitionBits().
inline unsigned partitionBitsFor(size_t expected);
/// Level >= 9: the first chunk of a partition (bytes, header included), doubled per new chunk up to the full size.
inline size_t firstChunkBytes() {
   static const size_t value = [] {
      const char* s = std::getenv("FACTDB_UHT_CHUNK0");
      return s ? static_cast<size_t>(std::strtoull(s, nullptr, 10)) : size_t{512};
   }();
   return value;
}
inline size_t smallTableLimit();
inline unsigned partitionBitsFor(size_t expected) {
   static const size_t perPartition = [] {
      const char* s = std::getenv("FACTDB_UHT_PART_ENTRIES");
      if (s) return std::max<size_t>(1, std::strtoull(s, nullptr, 10));
      const long l2 = ::sysconf(_SC_LEVEL2_CACHE_SIZE);
      return l2 > 0 ? static_cast<size_t>(l2) / 64 : size_t{7680};
   }();
   // the partitions bound the build tasks (one task per partition range): keep min(expected / 512, 2 * DOP) of them
   // (FACTDB_UHT_TASKS_PER_THREAD, default 2), so a small table still builds in parallel
   static const size_t tasksPerThread = [] {
      const char* s = std::getenv("FACTDB_UHT_TASKS_PER_THREAD");
      return s ? std::max<size_t>(1, std::strtoull(s, nullptr, 10)) : size_t{2};
   }();
   const unsigned maxBits = partitionBits();
   if (level() < 11 || expected == ~size_t{0}) return maxBits;
   if (expected <= smallTableLimit()) return 1;
   const size_t forTasks = std::min<size_t>((expected + 511) / 512, static_cast<size_t>(tbb::this_task_arena::max_concurrency()) * tasksPerThread);
   const size_t want = std::max((expected + perPartition - 1) / perPartition, forTasks);
   unsigned b = 1;
   while (b < maxBits && (size_t{1} << b) < want)
      ++b;
   return b;
}
#ifdef FACTDB_UHT_MEMBERFLAG
inline constexpr bool defaultHashFlag = false;
#else
inline constexpr bool defaultHashFlag = true;
#endif
inline size_t flatLimit() {
   static const size_t value = [] {
      const char* s = std::getenv("FACTDB_UHT_FLAT");
      return s ? static_cast<size_t>(std::strtoull(s, nullptr, 10)) : size_t{4096};
   }();
   return value;
}
/// Level >= 2: a table of at most this many entries is built serially in one pass: FACTDB_UHT_SMALL, default DOP * 100.
inline size_t smallTableLimit() {
   static const size_t value = [] {
      const char* s = std::getenv("FACTDB_UHT_SMALL");
      return s ? static_cast<size_t>(std::strtoull(s, nullptr, 10)) : static_cast<size_t>(tbb::this_task_arena::max_concurrency()) * 100;
   }();
   return value;
}
/// The process-wide pool of 1 MiB blocks (level >= 1). Keeps at most FACTDB_UHT_POOL_MB MiB (default 256) of free
/// blocks; a block returned beyond that is freed.
class BlockPool {
   public:
   static constexpr size_t blockBytes = 1ull << 20;

   private:
   std::mutex mutex;
   std::vector<char*> freeBlocks;
   size_t capBlocks;

   BlockPool() {
      const char* s = std::getenv("FACTDB_UHT_POOL_MB");
      capBlocks = s ? std::strtoull(s, nullptr, 10) : 256;
   }

   public:
   ~BlockPool() {
      for (char* b : freeBlocks)
         std::free(b);
   }
   static BlockPool& instance() {
      static BlockPool pool;
      return pool;
   }
   char* get() {
      {
         std::lock_guard lock(mutex);
         if (!freeBlocks.empty()) {
            char* b = freeBlocks.back();
            freeBlocks.pop_back();
            return b;
         }
      }
      // page-aligned, so a chunk of whole pages can be returned with madvise (level >= 7)
      auto* b = static_cast<char*>(std::aligned_alloc(4096, blockBytes));
      if (!b) throw std::bad_alloc();
      return b;
   }
   void put(char* b) {
      {
         std::lock_guard lock(mutex);
         if (freeBlocks.size() < capBlocks) {
            freeBlocks.push_back(b);
            return;
         }
      }
      std::free(b);
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace unchained_build
// ---------------------------------------------------------------------------------------------------
/// A hash table without chains: after finalize() every entry lives in one array, sorted by slot, and the directory
/// holds each slot's begin offset (slot s spans [directory[s], directory[s + 1])). A slot's entries are adjacent, so
/// walking a chain reads consecutive memory instead of chasing a `next` pointer per entry (one cache miss per step).
///
/// Same interface and contract as ChainingHashTable, so generated code, ChainList and the view cursors take either:
/// lookup(hash) returns an entry with that hash (no key compare), lookupNext(e) the next entry of the slot with e's hash
/// and key. lookupNext is static: the last entry of each slot carries `lastInSlot` (HashFlag: bit 63 of its stored
/// hash), so a walk stops without the table.
/// Within a slot the entries are not grouped by key, so lookupNext scans past other keys of the slot.
///
/// Build, after Birler et al. (DaMoN '24, 3.3.1): insert() writes into slabs, a chunk per thread and partition (the
/// hash's top bits), carved from 1 MiB blocks. finalize() builds each partition's contiguous directory range (count,
/// prefix sum, scatter) without atomics, several partitions per task or serially for a small table, then frees or
/// pools the blocks. Entries do not move after finalize(). Levels of the build: see unchained_build.
template <typename K, typename V, bool HashFlag = unchained_build::defaultHashFlag>
class UnchainedHashTable {
   public:
   using ValueType = V;

   struct EntryWithFlag {
      private:
      uint64_t hash = 0;

      public:
      K key;

      private:
      /// The last entry of its slot: lookupNext() stops here.
      bool lastInSlot = false;

      public:
      V val;
      friend class UnchainedHashTable;

      EntryWithFlag(uint64_t h, K&& k, V&& v) : hash(h), key(std::move(k)), val(std::move(v)) {}
      EntryWithFlag(EntryWithFlag&&) noexcept = default;
   };
   /// HashFlag: after finalize(), bit 63 of `hash` flags the last entry of its slot (the hash's own bit 63 is the
   /// same for all entries of a slot, see the level notes).
   struct EntryHashFlag {
      private:
      uint64_t hash = 0;

      public:
      K key;
      V val;
      friend class UnchainedHashTable;

      EntryHashFlag(uint64_t h, K&& k, V&& v) : hash(h), key(std::move(k)), val(std::move(v)) {}
      EntryHashFlag(EntryHashFlag&&) noexcept = default;
   };
   using Entry = std::conditional_t<HashFlag, EntryHashFlag, EntryWithFlag>;

   private:
   static constexpr uint64_t flagBit = 1ull << 63;
   /// The stored hash equals the probe hash (HashFlag: in the low 63 bits; bit 63 is the slot's, see above).
   static bool sameHash(uint64_t stored, uint64_t probe) noexcept {
      if constexpr (HashFlag)
         return ((stored ^ probe) << 1) == 0;
      else
         return stored == probe;
   }
   static bool isLastInSlot(const Entry& e) noexcept {
      if constexpr (HashFlag)
         return e.hash >> 63;
      else
         return e.lastInSlot;
   }

   /// Partition = the hash's top `bits` bits (bits = the table's pBits).
   static size_t partitionOf(uint64_t hash, unsigned bits) noexcept { return hash >> (64 - bits); }

   /// A chunk: the next (older) chunk of its partition, the end of its capacity, then entries.
   struct ChunkHeader {
      ChunkHeader* next;
      void* limit;
   };
   static constexpr size_t entryOffset = (sizeof(ChunkHeader) + alignof(Entry) - 1) / alignof(Entry) * alignof(Entry);
   static constexpr size_t chunkBytes = (std::max<size_t>(8192, entryOffset + sizeof(Entry)) + 63) / 64 * 64;
   static constexpr size_t entriesPerChunk = (chunkBytes - entryOffset) / sizeof(Entry);
   static constexpr size_t chunksPerBlock = std::max<size_t>(1, (1ull << 20) / chunkBytes);
   static Entry* firstEntry(ChunkHeader* chunk) { return reinterpret_cast<Entry*>(reinterpret_cast<char*>(chunk) + entryOffset); }
   /// Blocks of this entry type fit the pool's 1 MiB blocks (level >= 1); otherwise they are allocated directly.
   static constexpr bool poolable = chunksPerBlock * chunkBytes <= unchained_build::BlockPool::blockBytes;
   static_assert(alignof(Entry) <= 64);
   /// Levels 7 and 8: chunks are whole pages of pool blocks, so they can be returned to the OS one by one.
   static constexpr bool pageable = poolable && chunkBytes % 4096 == 0;

   public:
   /// Below level 2: a table at most this large is built serially, as parallel tasks would cost more than the build.
   static constexpr size_t serialBuildLimit = 32768;
   /// Level >= 2: a thread's first entries are collected unpartitioned, up to this many (FACTDB_UHT_FLAT, default 4096).
   static size_t flatLimit() { return unchained_build::flatLimit(); }

   /// One thread's collected entries: per partition a list of chunks (newest first) and the free range of the newest.
   /// Level >= 2: before that, up to flatLimit entries in unpartitioned chunks (all full except the last).
   /// The per-partition state is allocated when the thread first needs a partition.
   struct LocalEntries {
      struct FlatChunk {
         Entry* begin;
         size_t capacity;
      };
      struct Part {
         ChunkHeader* head = nullptr;
         Entry* cur = nullptr;
         Entry* end = nullptr;
         size_t count = 0;
         /// the size of the partition's next chunk (level >= 9: grows; else always chunkBytes)
         size_t nextBytes = chunkBytes;
      };
      unsigned level = unchained_build::level();
      unsigned pBits = unchained_build::partitionBits();
      size_t pCount = size_t{1} << pBits;
      std::unique_ptr<Part[]> parts;
      std::vector<char*> blocks;
      char* blockCur = nullptr;
      char* blockEnd = nullptr;
      bool flat = level >= 2;
      std::vector<FlatChunk> flatChunks;
      Entry* flatCur = nullptr;
      Entry* flatEnd = nullptr;
      size_t flatCount = 0;
      size_t nextFlatBytes = 4096;
      /// level >= 5, counted in finalize (countFlatParts): unpartitioned entries per partition
      std::vector<uint32_t> flatPartCount;
      /// level >= 6, after sortFlat(): the unpartitioned entries sorted by partition; partition p's are
      /// [sortedOff[p], sortedOff[p + 1]) of `sorted`
      Entry* sorted = nullptr;
      std::vector<uint32_t> sortedOff;

      LocalEntries() = default;
      /// Level >= 11: the table's partition count (2^bits)
      explicit LocalEntries(unsigned bits) : pBits(bits), pCount(size_t{1} << bits) {}
      LocalEntries(const LocalEntries&) = delete;
      LocalEntries& operator=(const LocalEntries&) = delete;
      LocalEntries(LocalEntries&& other) noexcept
         : level(other.level), pBits(other.pBits), pCount(other.pCount), parts(std::move(other.parts)), blocks(std::move(other.blocks)), blockCur(other.blockCur),
           blockEnd(other.blockEnd), flat(other.flat), flatChunks(std::move(other.flatChunks)), flatCur(other.flatCur), flatEnd(other.flatEnd), flatCount(other.flatCount),
           nextFlatBytes(other.nextFlatBytes), flatPartCount(std::move(other.flatPartCount)), sorted(other.sorted), sortedOff(std::move(other.sortedOff)) {
         other.parts.reset();
         other.sorted = nullptr;
         other.blocks.clear();
         other.blockCur = other.blockEnd = nullptr;
         other.flatChunks.clear();
         other.flatCur = other.flatEnd = nullptr;
         other.flatCount = 0;
         other.flatPartCount.clear();
         other.sortedOff.clear();
      }
      ~LocalEntries() { release(); }

      /// Collected (partitioned) entries of partition p.
      size_t partCount(size_t p) const { return parts ? parts[p].count : 0; }

      /// Room for one more unpartitioned entry (level >= 2, while flat).
      Entry* allocateFlat() {
         if (flatCur == flatEnd) [[unlikely]] {
            size_t bytes = std::max(nextFlatBytes, (sizeof(Entry) + 63) / 64 * 64);
            auto* memory = static_cast<Entry*>(std::aligned_alloc(64, bytes));
            if (!memory) throw std::bad_alloc();
            flatChunks.push_back({memory, bytes / sizeof(Entry)});
            flatCur = memory;
            flatEnd = memory + bytes / sizeof(Entry);
            nextFlatBytes = std::min<size_t>(nextFlatBytes * 2, 64 << 10);
         }
         ++flatCount;
         return flatCur++;
      }
      /// Calls f(begin, end) for every range of unpartitioned entries.
      template <typename F>
      void forEachFlatRange(F&& f) {
         for (size_t i = 0; i != flatChunks.size(); ++i)
            f(flatChunks[i].begin, i + 1 == flatChunks.size() ? flatCur : flatChunks[i].begin + flatChunks[i].capacity);
      }
      /// Counts the unpartitioned entries per partition (level >= 5, in finalize).
      void countFlatParts() {
         flatPartCount.assign(pCount, 0);
         forEachFlatRange([&](Entry* b, Entry* e) {
            for (; b != e; ++b)
               ++flatPartCount[partitionOf(b->hash, pBits)];
         });
      }
      /// Moves the unpartitioned entries into `sorted`, ordered by partition (level >= 6).
      void sortFlat() {
         assert(!sorted && flatCount);
         countFlatParts();
         sorted = static_cast<Entry*>(std::aligned_alloc(64, (flatCount * sizeof(Entry) + 63) / 64 * 64));
         if (!sorted) throw std::bad_alloc();
         sortedOff.assign(pCount + 1, 0);
         for (size_t p = 0; p != pCount; ++p)
            sortedOff[p + 1] = sortedOff[p] + flatPartCount[p];
         assert(sortedOff[pCount] == flatCount);
         std::vector<uint32_t> pos(sortedOff.begin(), sortedOff.begin() + pCount);
         forEachFlatRange([&](Entry* b, Entry* e) {
            for (; b != e; ++b)
               new (sorted + pos[partitionOf(b->hash, pBits)]++) Entry(std::move(*b));
         });
         releaseFlat();
      }
      /// Destroys the sorted entries (moved-from after finalize) and frees their buffer.
      void releaseSorted() {
         if (!sorted) return;
         if constexpr (!std::is_trivially_destructible_v<Entry>)
            for (uint32_t i = 0; i != sortedOff[pCount]; ++i)
               sorted[i].~Entry();
         std::free(sorted);
         sorted = nullptr;
         sortedOff.clear();
      }
      /// Destroys the unpartitioned entries (moved-from after finalize) and frees their chunks.
      void releaseFlat() {
         if constexpr (!std::is_trivially_destructible_v<Entry>)
            forEachFlatRange([](Entry* b, Entry* e) {
               for (; b != e; ++b)
                  b->~Entry();
            });
         for (auto& c : flatChunks)
            std::free(c.begin);
         flatChunks.clear();
         flatCur = flatEnd = nullptr;
         flatCount = 0;
         flatPartCount.clear();
      }

      /// Room for one more entry of partition p.
      Entry* allocate(size_t p) {
         if (!parts) [[unlikely]] {
            parts.reset(new Part[pCount]);
            if (level >= 9) {
               const size_t minBytes = (entryOffset + sizeof(Entry) + 63) / 64 * 64;
               const size_t first = std::clamp((unchained_build::firstChunkBytes() + 63) / 64 * 64, minBytes, chunkBytes);
               for (size_t i = 0; i != pCount; ++i)
                  parts[i].nextBytes = first;
            }
         }
         Part& part = parts[p];
         if (part.cur == part.end) [[unlikely]] {
            const size_t bytes = part.nextBytes;
            if (level >= 9) part.nextBytes = std::min(chunkBytes, bytes * 2);
            if (static_cast<size_t>(blockEnd - blockCur) < bytes) {
               if (poolable && level >= 1)
                  blockCur = unchained_build::BlockPool::instance().get();
               else
                  blockCur = static_cast<char*>(std::aligned_alloc(64, chunksPerBlock * chunkBytes));
               if (!blockCur) throw std::bad_alloc();
               blocks.push_back(blockCur);
               blockEnd = blockCur + chunksPerBlock * chunkBytes;
            }
            auto* chunk = reinterpret_cast<ChunkHeader*>(blockCur);
            blockCur += bytes;
            const size_t capacity = (bytes - entryOffset) / sizeof(Entry);
            chunk->next = part.head;
            chunk->limit = firstEntry(chunk) + capacity;
            part.head = chunk;
            part.cur = firstEntry(chunk);
            part.end = part.cur + capacity;
         }
         ++part.count;
         return part.cur++;
      }
      /// Level 7/8: destroys partition p's (moved-from) collected entries and returns their chunks' pages to the OS;
      /// the chunks stay in their blocks (freed or pooled with them), the partition is empty afterwards.
      void releasePartitionPages(size_t p) {
         if (!parts) return;
         Part& part = parts[p];
         for (ChunkHeader* chunk = part.head; chunk;) {
            ChunkHeader* next = chunk->next;
            if constexpr (!std::is_trivially_destructible_v<Entry>) {
               Entry* last = chunk == part.head ? part.cur : static_cast<Entry*>(chunk->limit);
               for (Entry* e = firstEntry(chunk); e != last; ++e)
                  e->~Entry();
            }
            ::madvise(chunk, chunkBytes, MADV_DONTNEED);
            chunk = next;
         }
         part.head = nullptr;
         part.cur = part.end = nullptr;
      }
      /// Calls f(begin, end) for every range of collected entries of partition p.
      template <typename F>
      void forEachRange(size_t p, F&& f) {
         if (!parts) return;
         const Part& part = parts[p];
         for (ChunkHeader* chunk = part.head; chunk; chunk = chunk->next)
            f(firstEntry(chunk), chunk == part.head ? part.cur : static_cast<Entry*>(chunk->limit));
      }
      /// Calls f(entry) for every collected entry of partition p.
      template <typename F>
      void forEach(size_t p, F&& f) {
         forEachRange(p, [&](Entry* b, Entry* e) {
            for (; b != e; ++b)
               f(*b);
         });
      }
      /// Destroys the collected entries (moved-from after finalize) and frees every block.
      void release() {
         releaseFlat();
         releaseSorted();
         if constexpr (!std::is_trivially_destructible_v<Entry>)
            if (parts)
               for (size_t p = 0; p != pCount; ++p)
                  forEach(p, [](Entry& e) { e.~Entry(); });
         for (char* block : blocks)
            if (poolable && level >= 1)
               unchained_build::BlockPool::instance().put(block);
            else
               std::free(block);
         blocks.clear();
         parts.reset();
         blockCur = blockEnd = nullptr;
      }
   };

   private:
   /// Level >= 11: the expected entries (constructor argument; ~0: unknown) and the partitions chosen from them (log2)
   size_t expectedEntries = ~size_t{0};
   unsigned pBits = unchained_build::partitionBits();
   tbb::enumerable_thread_specific<LocalEntries> entries{[bits = pBits] { return LocalEntries(bits); }};
   /// Slot s spans [directory[s], directory[s + 1]) of `values`; 2^(64 - shift) + 1 offsets.
   uint64_t* directory = nullptr;
   Entry* values = nullptr;
   uint32_t hashTableShift = 0;
   size_t sizeVal = 0;
   bool finalized = false;
   /// Level >= 3: `values` lies in the directory's allocation (freed with it).
   bool valuesInDirectory = false;
   /// Level 8: the mapping that holds directory and entries (munmap'ed by release()), else null.
   void* mapBase = nullptr;
   size_t mapBytes = 0;

   size_t slotCount() const { return 1ull << (64 - hashTableShift); }
   static uint64_t computeSlot(uint64_t hash, uint32_t shift) noexcept { return hash >> shift; }

   void release() noexcept;

   public:
   UnchainedHashTable() = default;
   /// Level >= 11: `expected` = the optimizer's count of the build side's required tuples (generated code).
   explicit UnchainedHashTable(size_t expected) : expectedEntries(expected), pBits(unchained_build::partitionBitsFor(expected)) {}
   ~UnchainedHashTable() noexcept { release(); }
   UnchainedHashTable(UnchainedHashTable&) = delete;
   UnchainedHashTable(UnchainedHashTable&& other) noexcept;
   UnchainedHashTable& operator=(const UnchainedHashTable&) = delete;
   UnchainedHashTable& operator=(UnchainedHashTable&&) = delete;

   LocalEntries& localEntries() { return entries.local(); }

   /// Collects an element; the index is built by finalize().
   void insert(uint64_t hash, K key, V&& val) noexcept;
   void insert(uint64_t hash, K key, V&& val, LocalEntries& local) noexcept;
   [[nodiscard]] bool couldContain(uint64_t hash) const noexcept;
   [[nodiscard]] bool contains(uint64_t hash) const noexcept { return lookup(hash) != nullptr; }
   [[nodiscard]] Entry* lookup(uint64_t hash) const noexcept;
   [[nodiscard]] const Entry* lookup(uint64_t hash, std::tuple<size_t, size_t, size_t, size_t>& stats) const noexcept;
   /// The next entry of `ptr`'s slot with the same hash and key. Reads only the entries, so it needs no table.
   [[nodiscard]] static Entry* lookupNext(Entry* ptr) noexcept;
   [[nodiscard]] static const Entry* lookupNext(const Entry* ptr) noexcept { return lookupNext(const_cast<Entry*>(ptr)); }
   [[nodiscard]] size_t size() const { return sizeVal; }

   template <bool parallel>
   void finalize();
   void finalizeParallel() { finalize<true>(); }
   void finalizeSingleThreaded() { finalize<false>(); }

   void genStatistics(std::ostream& ostream) const noexcept;
};
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
UnchainedHashTable<K, V, HashFlag>::UnchainedHashTable(UnchainedHashTable&& other) noexcept
   : expectedEntries(other.expectedEntries), pBits(other.pBits), entries(std::move(other.entries)), directory(other.directory), values(other.values), hashTableShift(other.hashTableShift), sizeVal(other.sizeVal),
     finalized(other.finalized), valuesInDirectory(other.valuesInDirectory), mapBase(other.mapBase), mapBytes(other.mapBytes) {
   other.mapBase = nullptr;
   other.directory = nullptr;
   other.values = nullptr;
   other.sizeVal = 0;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
void UnchainedHashTable<K, V, HashFlag>::release() noexcept {
   if (values) {
      if constexpr (!std::is_trivially_destructible_v<Entry>)
         for (size_t i = 0; i != sizeVal; ++i)
            values[i].~Entry();
      if (!valuesInDirectory) free(values);
      values = nullptr;
   }
   if (mapBase)
      ::munmap(mapBase, mapBytes);
   else
      free(directory);
   mapBase = nullptr;
   directory = nullptr;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
void UnchainedHashTable<K, V, HashFlag>::insert(uint64_t hash, K key, V&& val) noexcept {
   insert(hash, std::move(key), std::move(val), entries.local());
   ++std::atomic_ref(sizeVal);
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
void UnchainedHashTable<K, V, HashFlag>::insert(uint64_t hash, K key, V&& val, LocalEntries& local) noexcept {
   if (local.flat) {
      if (local.flatCount < flatLimit()) {
         new (local.allocateFlat()) Entry(hash, std::move(key), std::move(val));
         return;
      }
      local.flat = false;
   }
   new (local.allocate(partitionOf(hash, local.pBits))) Entry(hash, std::move(key), std::move(val));
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
template <bool parallel>
void UnchainedHashTable<K, V, HashFlag>::finalize() {
   assert(!finalized);
   finalized = true;
   static_assert(alignof(Entry) <= alignof(std::max_align_t), "values comes from calloc");
   const unsigned level = unchained_build::level();
   static const bool trace = std::getenv("FACTDB_UHT_TRACE") != nullptr;
   // Diagnostics, on if set: FACTDB_UHT_TRACE prints one line per build, FACTDB_UHT_DETAIL per-phase wall times and
   // per-task sums; FACTDB_UHT_PREFAULT touches every page of directory + entries after the allocation, as its own
   // timed step, so the build afterwards runs on resident pages.
   static const bool detail = std::getenv("FACTDB_UHT_DETAIL") != nullptr;
   static const bool prefault = std::getenv("FACTDB_UHT_PREFAULT") != nullptr;
   std::atomic<uint64_t> dZero{0}, dCount{0}, dPrefix{0}, dScatter{0}, dMark{0}, dNonEmpty{0};
   // partitions of the collected entries (128 below level 9; level >= 11: chosen per table from the expected entries)
   const size_t pCount = size_t{1} << pBits;
   using clk = std::chrono::steady_clock;
   auto ns = [](clk::time_point a, clk::time_point b) { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()); };
   clk::time_point tSort, tAlloc, tPrefault;
   auto t0 = std::chrono::steady_clock::now();
   size_t nLocals = 0;

   size_t nFlat = 0, nPart = 0;
   for (auto& local : entries) {
      ++nLocals;
      nFlat += local.flatCount;
      if (local.parts)
         for (size_t p = 0; p != pCount; ++p)
            nPart += local.parts[p].count;
   }
   const size_t n = nFlat + nPart;
   sizeVal = n;
   // level >= 2: smallTableLimit() (default DOP * 100) instead of serialBuildLimit
   const size_t smallLimit = level >= 2 ? unchained_build::smallTableLimit() : serialBuildLimit;
   const bool small = !(parallel && n > smallLimit);
   // level >= 2, small: one serial pass over everything (partitioned or not); otherwise the unpartitioned entries
   // join the partitions first.
   const bool onePass = level >= 2 && n <= smallLimit;
   // level >= 5: P coarse tasks
   unsigned logP = pBits;
   if (level >= 5 && !onePass) {
      static const size_t perTask = [] {
         const char* e = std::getenv("FACTDB_UHT_TASKSIZE");
         return e ? std::max<size_t>(1, std::strtoull(e, nullptr, 10)) : size_t{512};
      }();
      size_t want = (n + perTask - 1) / perTask;
      logP = 1;
      while (logP < pBits && (size_t{1} << logP) < want)
         ++logP;
   }
   // level 5 reads the unpartitioned entries in place, a pass over them per task: fewer tasks while P * nFlat > 8M
   constexpr size_t filterBudget = size_t{8} << 20;
   while (level == 5 && !onePass && logP > 1 && (nFlat << logP) > filterBudget)
      --logP;
   const bool sortFlat = level >= 6 && !onePass && nFlat;
   const bool filterFlat = level == 5 && !onePass && nFlat && (nFlat << logP) <= filterBudget;
   if (sortFlat) {
      std::vector<LocalEntries*> locals;
      for (auto& local : entries)
         if (local.flatCount) locals.push_back(&local);
      auto sortOne = [&](size_t i) { locals[i]->sortFlat(); };
      if (parallel && locals.size() > 1)
         tbb::parallel_for(size_t{0}, locals.size(), sortOne);
      else
         for (size_t i = 0; i != locals.size(); ++i)
            sortOne(i);
   } else if (nFlat && !onePass && !filterFlat) {
      std::vector<LocalEntries*> locals;
      for (auto& local : entries)
         if (local.flatCount) locals.push_back(&local);
      auto distribute = [&](size_t i) {
         LocalEntries& local = *locals[i];
         local.forEachFlatRange([&](Entry* b, Entry* e) {
            for (; b != e; ++b)
               new (local.allocate(partitionOf(b->hash, pBits))) Entry(std::move(*b));
         });
         local.releaseFlat();
         local.flat = false;
      };
      if (parallel && locals.size() > 1)
         tbb::parallel_for(size_t{0}, locals.size(), distribute);
      else
         for (size_t i = 0; i != locals.size(); ++i)
            distribute(i);
   } else if (filterFlat) {
      for (auto& local : entries)
         if (local.flatCount) local.countFlatParts();
   }

   tSort = clk::now();
   // partBase[p]: the first position of partition p's entries in `values`
   std::vector<uint64_t> partBase(pCount + 1, 0);
   for (auto& local : entries) {
      if (local.parts)
         for (size_t p = 0; p != pCount; ++p)
            partBase[p + 1] += local.parts[p].count;
      if (filterFlat && !local.flatPartCount.empty())
         for (size_t p = 0; p != pCount; ++p)
            partBase[p + 1] += local.flatPartCount[p];
      if (local.sorted)
         for (size_t p = 0; p != pCount; ++p)
            partBase[p + 1] += local.sortedOff[p + 1] - local.sortedOff[p];
   }
   for (size_t p = 0; p != pCount; ++p)
      partBase[p + 1] += partBase[p];
   assert(partBase[pCount] + (onePass ? nFlat : 0) == n);

   // The same table size as ChainingHashTable: at least 16 slots, at least n + n/8.
   {
      uint64_t minSize = std::max<uint64_t>(n + n / 8, 16);
      unsigned log2 = 64 - IntegerOperations<uint64_t>::clz(minSize);
      log2 += ((1ull << log2) < minSize);
      hashTableShift = 64 - log2;
   }
   const size_t slots = slotCount();
   const uint32_t shift = hashTableShift;
   // level >= 3: one allocation, directory first; the directory is zeroed by the task that counts into it
   const bool zeroLater = level >= 3;
   if (level >= 3) {
      size_t dirBytes = ((slots + 1) * sizeof(uint64_t) + 63) / 64 * 64;
      const size_t total = dirBytes + n * sizeof(Entry);
      char* memory;
      static const size_t hugeMin = [] {
         const char* e = std::getenv("FACTDB_UHT_HUGE_BYTES");
         return e ? static_cast<size_t>(std::strtoull(e, nullptr, 10)) : size_t{32} << 20;
      }();
      if (level == 8 && total >= hugeMin) {
         constexpr size_t huge = size_t{2} << 20;
         mapBytes = (total + huge - 1) / huge * huge + huge;
         void* m = ::mmap(nullptr, mapBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
         if (m == MAP_FAILED) throw std::bad_alloc();
         mapBase = m;
         memory = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(m) + huge - 1) / huge * huge);
         ::madvise(memory, (total + huge - 1) / huge * huge, MADV_HUGEPAGE);
      } else {
         memory = static_cast<char*>(std::malloc(total));
         if (!memory) throw std::bad_alloc();
      }
      directory = reinterpret_cast<uint64_t*>(memory);
      values = n ? reinterpret_cast<Entry*>(memory + dirBytes) : nullptr;
      valuesInDirectory = true;
   } else {
      directory = static_cast<uint64_t*>(TraceAllocations::calloc(slots + 1, sizeof(uint64_t)));
      values = n ? static_cast<Entry*>(TraceAllocations::calloc(n, sizeof(Entry))) : nullptr;
   }
   tAlloc = clk::now();
   if (prefault) {
      auto touch = [](char* b, size_t bytes) {
         if (!bytes) return;
         constexpr size_t page = 4096;
         const size_t pages = (bytes + page - 1) / page;
         tbb::parallel_for(tbb::blocked_range<size_t>(0, pages, 256), [&](const tbb::blocked_range<size_t>& r) {
            for (size_t i = r.begin(); i != r.end(); ++i)
               *reinterpret_cast<volatile char*>(b + std::min(i * page, bytes - 1)) = 0;
         });
      };
      touch(reinterpret_cast<char*>(directory), (slots + 1) * sizeof(uint64_t));
      touch(reinterpret_cast<char*>(values), n * sizeof(Entry));
   }
   tPrefault = clk::now();
   const bool interleave = level >= 4;
   static const size_t releaseBytes = [] {
      const char* e = std::getenv("FACTDB_UHT_RELEASE_BYTES");
      return e ? static_cast<size_t>(std::strtoull(e, nullptr, 10)) : size_t{32} << 20;
   }();
   const bool releaseEarly = pageable && (level == 7 || level == 8) && n * sizeof(Entry) >= releaseBytes;
   // level >= 10 with HashFlag: no mark pass (see the level notes)
   const bool fold = HashFlag && level >= 10;

   // Count per slot, optionally four entries at a time (the slot loads before the directory updates).
   auto countRange = [&](Entry* b, Entry* e) {
      if (interleave)
         for (; e - b >= 4; b += 4) {
            uint64_t s0 = computeSlot(b[0].hash, shift), s1 = computeSlot(b[1].hash, shift), s2 = computeSlot(b[2].hash, shift),
                     s3 = computeSlot(b[3].hash, shift);
            ++directory[s0];
            ++directory[s1];
            ++directory[s2];
            ++directory[s3];
         }
      for (; b != e; ++b)
         ++directory[computeSlot(b->hash, shift)];
   };
   // Scatter (move-construct into the slot's next position), optionally four at a time: positions first, then moves.
   // Fold: the slot's offset is its end (flagged if the slot is non-empty) and counts down; the entry placed first
   // takes the flag. HashFlag without Fold: the flag bit is cleared here and set by the mark pass.
   auto scatterRange = [&]<bool Fold>(Entry* b, Entry* e, [[maybe_unused]] uint64_t limit) {
      auto take = [&](uint64_t slot, uint64_t& flag) -> uint64_t {
         if constexpr (Fold) {
            const uint64_t d = directory[slot];
            flag = d & flagBit;
            const uint64_t pos = (d & ~flagBit) - 1;
            directory[slot] = pos;
            return pos;
         } else {
            flag = 0;
            return directory[slot]++;
         }
      };
      auto put = [&](uint64_t pos, [[maybe_unused]] uint64_t flag, Entry& src) {
         assert(pos < limit);
         Entry* dst = new (values + pos) Entry(std::move(src));
         if constexpr (HashFlag) dst->hash = (dst->hash & ~flagBit) | flag;
      };
      if (interleave)
         for (; e - b >= 4; b += 4) {
            uint64_t f0, f1, f2, f3;
            uint64_t p0 = take(computeSlot(b[0].hash, shift), f0);
            uint64_t p1 = take(computeSlot(b[1].hash, shift), f1);
            uint64_t p2 = take(computeSlot(b[2].hash, shift), f2);
            uint64_t p3 = take(computeSlot(b[3].hash, shift), f3);
            put(p0, f0, b[0]);
            put(p1, f1, b[1]);
            put(p2, f2, b[2]);
            put(p3, f3, b[3]);
         }
      for (; b != e; ++b) {
         uint64_t f;
         uint64_t pos = take(computeSlot(b->hash, shift), f);
         put(pos, f, *b);
      }
   };

   // Whether an unpartitioned entry belongs to partitions [firstPart, endPart) (level 5).
   auto inParts = [bits = pBits](const Entry& e, size_t firstPart, size_t endPart) { return partitionOf(e.hash, bits) - firstPart < endPart - firstPart; };
   // Builds slots [firstSlot, endSlot), at [beginPos, endPos) of `values`, from partitions [firstPart, endPart) (with
   // withFlat also the unpartitioned entries): count, prefix sum, scatter. Without fold, then shift the offsets back
   // to the slots' begins and mark each non-empty slot's last entry.
   auto build = [&](size_t firstPart, size_t endPart, size_t firstSlot, size_t endSlot, bool withFlat, uint64_t beginPos, uint64_t endPos) {
      const bool filtered = withFlat && (endPart - firstPart) != pCount;
      clk::time_point lapStart = detail ? clk::now() : clk::time_point{};
      auto lap = [&](std::atomic<uint64_t>& acc) {
         if (!detail) return;
         const auto lapEnd = clk::now();
         acc.fetch_add(ns(lapStart, lapEnd), std::memory_order_relaxed);
         lapStart = lapEnd;
      };
      if (zeroLater) std::memset(directory + firstSlot, 0, (endSlot - firstSlot) * sizeof(uint64_t));
      lap(dZero);
      for (auto& local : entries) {
         for (size_t p = firstPart; p != endPart; ++p)
            local.forEachRange(p, countRange);
         if (filtered)
            local.forEachFlatRange([&](Entry* b, Entry* e) {
               for (; b != e; ++b)
                  if (inParts(*b, firstPart, endPart)) ++directory[computeSlot(b->hash, shift)];
            });
         else if (withFlat)
            local.forEachFlatRange(countRange);
         if (local.sorted) countRange(local.sorted + local.sortedOff[firstPart], local.sorted + local.sortedOff[endPart]);
      }
      lap(dCount);
      uint64_t sum = beginPos, nonEmpty = 0;
      if (fold)
         for (size_t s = firstSlot; s != endSlot; ++s) {
            uint64_t count = directory[s];
            sum += count;
            directory[s] = sum | (count ? flagBit : 0);
            nonEmpty += count != 0;
         }
      else
         for (size_t s = firstSlot; s != endSlot; ++s) {
            uint64_t count = directory[s];
            directory[s] = sum;
            sum += count;
            nonEmpty += count != 0;
         }
      assert(sum == endPos);
      if (detail) dNonEmpty.fetch_add(nonEmpty, std::memory_order_relaxed);
      lap(dPrefix);
      auto scatter = [&](Entry* b, Entry* e) {
         if (fold)
            scatterRange.template operator()<true>(b, e, endPos);
         else
            scatterRange.template operator()<false>(b, e, endPos);
      };
      for (auto& local : entries) {
         for (size_t p = firstPart; p != endPart; ++p)
            local.forEachRange(p, scatter);
         if (releaseEarly)
            for (size_t p = firstPart; p != endPart; ++p)
               local.releasePartitionPages(p);
         if (filtered)
            local.forEachFlatRange([&](Entry* b, Entry* e) {
               for (; b != e; ++b)
                  if (inParts(*b, firstPart, endPart)) scatter(b, b + 1);
            });
         else if (withFlat)
            local.forEachFlatRange(scatter);
         if (local.sorted) scatter(local.sorted + local.sortedOff[firstPart], local.sorted + local.sortedOff[endPart]);
      }
      lap(dScatter);
      if (!fold) {
         uint64_t begin = beginPos;
         for (size_t s = firstSlot; s != endSlot; ++s) {
            uint64_t end = directory[s];
            if (end != begin) {
               if constexpr (HashFlag)
                  values[end - 1].hash |= flagBit;
               else
                  values[end - 1].lastInSlot = true;
            }
            directory[s] = begin;
            begin = end;
         }
      }
      lap(dMark);
   };

   auto t1 = std::chrono::steady_clock::now();
   const unsigned slotBits = 64 - shift;
   if (onePass) {
      build(0, pCount, 0, slots, true, 0, n);
   } else if (level >= 5 && slotBits >= pBits) {
      // P = 2^logP tasks, task c builds the partitions [c * F, (c + 1) * F), which own a contiguous slot range
      const size_t P = size_t{1} << logP, F = pCount / P;
      const unsigned k = slotBits - pBits;
      auto buildCoarse = [&](size_t c) { build(c * F, (c + 1) * F, (c * F) << k, ((c + 1) * F) << k, filterFlat, partBase[c * F], partBase[(c + 1) * F]); };
      if (!small)
         tbb::parallel_for(size_t{0}, P, buildCoarse);
      else
         for (size_t c = 0; c != P; ++c)
            buildCoarse(c);
   } else if (slotBits >= pBits) {
      // each partition owns the slots [p << k, (p + 1) << k)
      const unsigned k = slotBits - pBits;
      auto buildPartition = [&](size_t p) { build(p, p + 1, p << k, (p + 1) << k, false, partBase[p], partBase[p + 1]); };
      if (!small)
         tbb::parallel_for(size_t{0}, pCount, buildPartition);
      else
         for (size_t p = 0; p != pCount; ++p)
            buildPartition(p);
   } else {
      // fewer slots than partitions: one pass over everything (with unpartitioned entries left in place, level 5)
      build(0, pCount, 0, slots, filterFlat, 0, n);
   }
   auto t2 = std::chrono::steady_clock::now();
   // the collected entries are moved from: destroy them and free the blocks in one go
   for (auto& local : entries)
      local.release();
   directory[slots] = n;
   if (trace) {
      auto t3 = std::chrono::steady_clock::now();
      auto us = [](auto a, auto b) { return std::chrono::duration<double, std::micro>(b - a).count(); };
      std::fprintf(stderr, "uht level=%u pbits=%u expected=%lld n=%zu flat=%zu locals=%zu slots=%zu path=%s prep=%.1fus build=%.1fus release=%.1fus\n", level, pBits, expectedEntries == ~size_t{0} ? -1ll : static_cast<long long>(expectedEntries), n, nFlat, nLocals, slots,
                   onePass ? "onepass" : sortFlat ? "coarse-sorted" :
                      filterFlat                  ? "coarse-filtered" :
                      level >= 5                  ? "coarse" :
                                                    (slotBits >= pBits ? (small ? "serial-parts" : "parallel-parts") : "fewslots"),
                   us(t0, t1), us(t1, t2), us(t2, t3));
   }
   if (detail) {
      auto t3 = clk::now();
      auto ms = [&](clk::time_point a, clk::time_point b) { return ns(a, b) / 1e6; };
      std::fprintf(stderr,
                   "uhtd level=%u pbits=%u fold=%d n=%zu nonEmptySlots=%llu sizeofEntry=%zu K=%zu V=%zu tasks=%zu prefault=%d | wall ms: sort %.3f alloc %.3f prefault %.3f build %.3f release %.3f total %.3f | "
                   "task-sum ms: zero %.3f count %.3f prefix %.3f scatter %.3f mark %.3f\n",
                   level, pBits, fold ? 1 : 0, n, static_cast<unsigned long long>(dNonEmpty.load()), sizeof(Entry), sizeof(K), sizeof(V), onePass ? size_t{1} : size_t{1} << logP, prefault ? 1 : 0, ms(t0, tSort), ms(tSort, tAlloc), ms(tAlloc, tPrefault), ms(t1, t2),
                   ms(t2, t3), ms(t0, t3), dZero / 1e6, dCount / 1e6, dPrefix / 1e6, dScatter / 1e6, dMark / 1e6);
   }
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
bool UnchainedHashTable<K, V, HashFlag>::couldContain(uint64_t hash) const noexcept {
   assert(finalized);
   auto slot = computeSlot(hash, hashTableShift);
   return directory[slot] != directory[slot + 1];
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
typename UnchainedHashTable<K, V, HashFlag>::Entry* UnchainedHashTable<K, V, HashFlag>::lookup(uint64_t hash) const noexcept {
   assert(finalized);
   auto slot = computeSlot(hash, hashTableShift);
   Entry* cur = values + directory[slot];
   Entry* end = values + directory[slot + 1];
#ifdef FACTDB_QUERY_COUNTERS
   size_t hops = 0;
   for (; cur != end; ++cur, ++hops)
      if (sameHash(cur->hash, hash)) {
         FACTDB_COUNT_LOOKUP(hops);
         return cur;
      }
   FACTDB_COUNT_LOOKUP(hops);
#else
   for (; cur != end; ++cur)
      if (sameHash(cur->hash, hash))
         return cur;
#endif
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
const typename UnchainedHashTable<K, V, HashFlag>::Entry* UnchainedHashTable<K, V, HashFlag>::lookup(uint64_t hash, std::tuple<size_t, size_t, size_t, size_t>& stats) const noexcept {
   auto slot = computeSlot(hash, hashTableShift);
   size_t length = 0;
   for (Entry *cur = values + directory[slot], *end = values + directory[slot + 1]; cur != end; ++cur) {
      ++length;
      if (sameHash(cur->hash, hash)) {
         std::atomic_ref(std::get<0>(stats)) += length;
         std::atomic_ref(std::get<2>(stats))++;
         return cur;
      }
   }
   std::atomic_ref(std::get<1>(stats)) += length;
   std::atomic_ref(std::get<3>(stats))++;
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
typename UnchainedHashTable<K, V, HashFlag>::Entry* UnchainedHashTable<K, V, HashFlag>::lookupNext(Entry* cur) noexcept {
   assert(cur);
   const auto hash = cur->hash;
   const auto& key = cur->key;
#ifdef FACTDB_QUERY_COUNTERS
   const void* visited = cur;
   size_t hops = 1;
   while (!isLastInSlot(*cur)) {
      ++cur;
      if (sameHash(cur->hash, hash) && cur->key == key) {
         FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
         return cur;
      }
      ++hops;
   }
   FACTDB_COUNT_LOOKUP_NEXT(visited, hops);
#else
   while (!isLastInSlot(*cur)) {
      ++cur;
      if (sameHash(cur->hash, hash) && cur->key == key)
         return cur;
   }
#endif
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
template <typename K, typename V, bool HashFlag>
void UnchainedHashTable<K, V, HashFlag>::genStatistics(std::ostream& ostream) const noexcept {
   if (!finalized) {
      ostream << "No hashtable built so far." << std::endl;
      return;
   }
   size_t minSlot = std::numeric_limits<size_t>::max(), maxSlot = 0, nonEmpty = 0;
   for (size_t s = 0; s != slotCount(); ++s) {
      size_t length = directory[s + 1] - directory[s];
      minSlot = std::min(minSlot, length);
      maxSlot = std::max(maxSlot, length);
      nonEmpty += length != 0;
   }
   ostream << "htStats: [chunks: " << slotCount() << ", min: " << minSlot << ", max: " << maxSlot << ", total: " << sizeVal
           << ", avg: " << sizeVal * 1. / slotCount() << ", non-empty: " << nonEmpty << ", avg n-e: " << sizeVal * 1. / nonEmpty << "]" << std::endl; // NOLINT
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
