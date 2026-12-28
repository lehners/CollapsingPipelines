#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/alloc/TraceAllocations.hpp"
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB::infra::list {
// ---------------------------------------------------------------------------------------------------
constexpr inline unsigned long next_power_of_two(unsigned long v) {
   v--;
   v |= v >> 1;
   v |= v >> 2;
   v |= v >> 4;
   v |= v >> 8;
   v |= v >> 16;
   v++;
   return v;
}
// ---------------------------------------------------------------------------------------------------
inline bool is_power_of_two(unsigned long v) {
   return (v & (v - 1)) == 0;
}
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam, size_t inlinedChunksParam = 0>
class HybridFastDeque;
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam, size_t inlinedChunksParam = 0>
class FastDeque {
   public:
   using ElementType = ElementTypeParam;
   using Allocator = TracingAllocator<uint8_t>;

   private:
   friend class HybridFastDeque<ElementTypeParam, inlinedChunksParam>;

   [[nodiscard]] static constexpr size_t chunkSize(size_t chunkIdx) { return 1ul << chunkIdx; }
   [[nodiscard]] static constexpr size_t chunkStartIdx(size_t chunkIdx) { return (1ul << chunkIdx) - 1; }
   // `| 1` keeps clz defined at 0 without moving the top bit of any other value; still branch-free bsr + cmov
   [[nodiscard]] static constexpr size_t chunkCount(size_t targetSize) { return (64 - __builtin_clzll(targetSize | 1)) * (targetSize != 0); }
   [[nodiscard]] constexpr size_t chunkCount() const { return chunkCount(size_); }

   static constexpr size_t inlinedChunks = inlinedChunksParam;
   static constexpr size_t inlinedElements = chunkStartIdx(inlinedChunks); // -1 for idx +1 for next chunk
   alignas(ElementType) uint8_t firstChunkBuffer[sizeof(ElementType) * inlinedElements];
   ElementType** chunks = nullptr;
   size_t size_ = 0;

   ElementType* getInlinedChunk() { return reinterpret_cast<ElementType*>(firstChunkBuffer); }
   const ElementType* getInlinedChunk() const { return reinterpret_cast<const ElementType*>(firstChunkBuffer); }

   [[gnu::always_inline]] ElementType* allocateChunk(size_t chunkIdx) {
      if (chunkIdx < inlinedChunks) return getInlinedChunk();
      ElementType* allocation = reinterpret_cast<ElementType*>(Allocator{}.allocate(chunkSize(chunkIdx) * sizeof(ElementType)));
      allocation -= chunkStartIdx(chunkIdx); // move pointer by index for easier access (no computations required)
      return allocation;
   }

   public:
   FastDeque() = default;
   FastDeque(FastDeque&& other) noexcept : chunks(std::move(other.chunks)), size_(other.size_) {
      // the inlined elements live in the object: construct them anew here (this buffer is raw storage), end them in other
      for (size_t i = 0, count = size_ < inlinedElements ? size_ : inlinedElements; i != count; ++i) {
         new (static_cast<void*>(getInlinedChunk() + i)) ElementType(std::move(other.getInlinedChunk()[i]));
         other.getInlinedChunk()[i].~ElementType();
      }
      other.chunks = nullptr;
      other.size_ = 0;
      if (chunks != nullptr) {
         for (size_t i = 0; i != inlinedChunks; ++i) {
            chunks[i] = getInlinedChunk();
         }
      }
   }

   template <bool IsConst>
   class iterator_base {
      public:
      using ElementTypePtr = std::conditional_t<IsConst, const ElementType*, ElementType*>;
      using ElementTypeRef = std::conditional_t<IsConst, const ElementType&, ElementType&>;
      using pointer = ElementTypePtr;
      using reference = ElementTypeRef;
      using difference_type = std::ptrdiff_t;
      using iterator_category = std::random_access_iterator_tag;

      private:
      friend class FastDeque;

      ElementType** curChunk = nullptr;
      ElementTypePtr curElement = nullptr;
      size_t idx_ = 0;
      size_t size_ = 0;

      /// the iterator at `element`, index `idx`, whose chunk is known: skips the chunk arithmetic of `+= idx`
      static iterator_base at(ElementType** chunk, ElementTypePtr element, size_t size, size_t idx) {
         iterator_base it;
         it.curChunk = chunk;
         it.curElement = element;
         it.idx_ = idx;
         it.size_ = size;
         return it;
      }

      public:
      iterator_base() = default;
      iterator_base(ElementType** chunk, ElementTypePtr firstChunkBuffer, size_t size, size_t idx = 0)
         : curChunk(chunk), curElement(inlinedChunks == 0 ? (chunk ? chunk[0] : nullptr) : firstChunkBuffer), size_(size) {
         if (idx != 0) *this += idx;
      }

      [[gnu::always_inline]] iterator_base& operator++() {
         assert(size_ <= inlinedElements || (curChunk != nullptr && curElement != nullptr));

         ++idx_;
         // chunks are contiguous, so only the step onto a new chunk (idx_ + 1 a power of two) reloads the pointer
         if (size_ > inlinedElements && ((idx_ + 1) & idx_) == 0) [[unlikely]] {
            ++curChunk;
            curElement = *curChunk + idx_;
         } else {
            ++curElement;
         }
         return *this;
      }

      [[gnu::always_inline]] iterator_base& operator--() {
         assert(idx_ != 0);
         --idx_;
         if (size_ > inlinedElements) {
            curChunk -= ((idx_ + 1) & (idx_ + 2)) == 0; // back one chunk if the old element was its first
            curElement = *curChunk + idx_;
         } else {
            --curElement;
         }
         return *this;
      }

      [[gnu::always_inline]] iterator_base& operator+=(const size_t diff) {
         assert(/* diff is unsigned */ idx_ + diff <= size_);
         assert(curChunk != nullptr || size_ <= inlinedElements);
         auto curChunkIdx = chunkCount(idx_ + 1);
         auto targetChunkIdx = chunkCount(idx_ + 1 + diff);

         idx_ += diff;
         if (size_ > inlinedElements) {
            curChunk += targetChunkIdx - curChunkIdx;
            curElement = *curChunk + idx_;
         } else {
            assert(curChunk == nullptr);
            curElement += diff;
         }
         return *this;
      }

      iterator_base operator+(size_t diff) const {
         iterator_base tmp = *this;
         return tmp += diff;
      }
      iterator_base operator-(size_t diff) const {
         iterator_base tmp = *this;
         return tmp += -diff;
      }
      difference_type operator-(const iterator_base& other) const { return static_cast<difference_type>(idx_) - static_cast<difference_type>(other.idx_); }

      /// compare two iterators for equality
      bool operator==(const iterator_base& other) const { return curChunk == other.curChunk && curElement == other.curElement; }
      /// compare two iterators for inequality
      bool operator!=(const iterator_base& other) const { return !(*this == other); }

      /// Dereference
      [[nodiscard]] reference operator*() const { return *curElement; }
      /// Member access
      [[nodiscard]] pointer operator->() const { return curElement; }

      /// sets the iterator to the end
      void setEnd() {
         curChunk = nullptr;
         curElement = nullptr;
      }
      /// is the iterator at the end?
      [[nodiscard]] bool isLast() const {
         auto res = idx_ == size_ || !curElement;
         return res;
      }
   };

   using const_iterator = iterator_base<true>;
   using iterator = iterator_base<false>;
   using Iterator = iterator;
   using ConstIterator = const_iterator;

   ~FastDeque() noexcept {
      if (!chunks) { // clear inline chunks
         auto inlineChunk = getInlinedChunk();
         for (size_t i = 0; i < size_; ++i, ++inlineChunk)
            inlineChunk->~ElementType();
      } else {
         for (size_t idx = 0, count = chunkCount(); idx < count; ++idx) {
            auto chunkStart = chunkStartIdx(idx);
            auto* curChunkIter = chunks[idx] + chunkStart;
            for (size_t i = 0; i < chunkSize(idx) && (chunkStart + i) < size_; ++i, ++curChunkIter) {
               curChunkIter->~ElementType();
            }
            if (idx >= inlinedChunks)
               Allocator{}.deallocate(reinterpret_cast<uint8_t*>(chunks[idx] + chunkStart), chunkSize(idx) * sizeof(ElementType));
         }
         auto curChunkSize = chunkCount(size_);
         Allocator{}.deallocate(reinterpret_cast<uint8_t*>(chunks), (next_power_of_two(curChunkSize) + 1) * sizeof(ElementType**));
         chunks = nullptr;
      }
   }

   [[nodiscard]] bool empty() const { return size_ == 0; }
   [[nodiscard]] size_t size() const { return size_; }

   void reserve(size_t /*targetSize*/) {
   }
   void resize(size_t targetSize) {
      if (targetSize > size_) {
         resizeImpl(targetSize);
         for (size_t i = 0; i < inlinedChunks; ++i) {
            chunks[i] = getInlinedChunk();
         }
      }
   }

   private:
   // The list's mutex lives in bits 1 and 2 of `chunks` (bit 0 is HybridFastDeque's tag), so it costs no bytes. They
   // are 0 outside a locked section; only lockedEmplaceBack reads `chunks` masked and keeps the bits on a write.
   static constexpr uintptr_t lockedBit = 2;
   static constexpr uintptr_t sleepersBit = 4;
   static constexpr uintptr_t lockBits = lockedBit | sleepersBit;
   static_assert(std::endian::native == std::endian::little, "the futex word is the pointer's low half");

   [[nodiscard]] static uintptr_t bitsOf(ElementType** p) { return reinterpret_cast<uintptr_t>(p); }
   [[nodiscard]] static ElementType** pointerOf(uintptr_t bits) { return reinterpret_cast<ElementType**>(bits); }
   [[nodiscard]] uint32_t* chunksLowHalf() { return reinterpret_cast<uint32_t*>(&chunks); }

   /// Atomically replaces `chunks` by `update(old bits)`, returns the old bits.
   template <typename Update>
   uintptr_t updateChunks(Update&& update, std::memory_order order) {
      std::atomic_ref<ElementType**> word(chunks);
      auto old = word.load(std::memory_order_relaxed);
      while (!word.compare_exchange_weak(old, pointerOf(update(bitsOf(old))), order, std::memory_order_relaxed)) {}
      return bitsOf(old);
   }

   // `locked`: the caller holds the lock, so the bits are set and other threads may add the sleeper bit meanwhile.
   // Unlocked, these are the plain member accesses: emplace_back keeps its code.
   template <bool locked>
   [[nodiscard]] ElementType** chunksUnlocked() {
      if constexpr (!locked)
         return chunks;
      else
         return pointerOf(bitsOf(std::atomic_ref<ElementType**>(chunks).load(std::memory_order_relaxed)) & ~lockBits);
   }

   template <bool locked>
   void storeChunks(ElementType** newChunks) {
      if constexpr (!locked) {
         chunks = newChunks;
      } else { // keep whatever bits are set
         assert((bitsOf(newChunks) & lockBits) == 0);
         updateChunks([&](uintptr_t old) { return bitsOf(newChunks) | (old & lockBits); }, std::memory_order_relaxed);
      }
   }

   template <bool locked>
   void resizeChunkArray(size_t targetChunkCount) {
      auto curChunkSize = chunkCount(size_);
      auto currentCapacity = next_power_of_two(curChunkSize);
      auto requiredCapacity = next_power_of_two(targetChunkCount);

      if (requiredCapacity > currentCapacity) [[unlikely]] {
         auto* oldChunks = chunksUnlocked<locked>();
         storeChunks<locked>(reinterpret_cast<ElementType**>(Allocator{}.allocate((requiredCapacity + 1) * sizeof(ElementType**))));
         if (oldChunks) [[likely]] {
            std::memcpy(chunksUnlocked<locked>(), oldChunks, currentCapacity * sizeof(ElementType**));
            Allocator{}.deallocate(reinterpret_cast<uint8_t*>(oldChunks), (currentCapacity + 1) * sizeof(ElementType**));
         }
         // assume that all chunks between curChunkSize and targetChunkCount will be written later on, hence we do not have to set them to 0
         std::memset(chunksUnlocked<locked>() + targetChunkCount, 0, (requiredCapacity - targetChunkCount + 1) * sizeof(ElementType**));
      }
   }

   template <bool locked>
   [[gnu::always_inline]] inline ElementType* resizeImplByOne() {
      // returns a pointer to the last chunk
      auto curChunkSize = chunkCount(size_);
      if (curChunkSize < inlinedChunks) {
         return getInlinedChunk();
      }

      if ((size_ & (size_ + 1)) != 0) [[likely]]
         return chunksUnlocked<locked>()[curChunkSize - 1];

      // one more chunk; the chunk pointer array grows in powers of two
      auto targetChunkSize = curChunkSize + 1;
      resizeChunkArray<locked>(targetChunkSize);
      if (curChunkSize == inlinedChunks) {
         for (size_t i = 0; i < inlinedChunks; ++i) {
            chunksUnlocked<locked>()[i] = getInlinedChunk();
         }
      }
      chunksUnlocked<locked>()[targetChunkSize - 1] = allocateChunk(targetChunkSize - 1);
      return chunksUnlocked<locked>()[targetChunkSize - 1];
   }

   template <bool locked, typename... Args>
   [[gnu::always_inline]] inline iterator emplaceBack(Args&&... args) {
      auto* curChunk = resizeImplByOne<locked>();
      auto curIdx = size_++;
      new (static_cast<void*>(curChunk + curIdx)) ElementType(std::forward<Args>(args)...);
      // the new element is the last one: its chunk is the last chunk, or the list is still all inline
      auto* chunksArray = chunksUnlocked<locked>();
      return iterator::at(size_ > inlinedElements ? chunksArray + (chunkCount(size_) - 1) : chunksArray, curChunk + curIdx, size_, curIdx);
   }

   public:
   /// Drepper's futex mutex on the low 32 bits of `chunks`: no spinning, an unlock wakes a sleeper only if one
   /// announced itself. Lock the list as a whole, `std::lock_guard(list)`; append with lockedEmplaceBack meanwhile.
   void lock() {
      bool wasLocked = false;
      updateChunks([&](uintptr_t word) { wasLocked = word & lockedBit; return word | lockedBit; }, std::memory_order_acquire);
      if (!wasLocked) return;
      // contended: announce a sleeper and sleep while the lock is held; a changed word makes the wait return at once
      uintptr_t old;
      while ((old = updateChunks([](uintptr_t word) { return word | lockBits; }, std::memory_order_acquire)) & lockedBit)
         syscall(SYS_futex, chunksLowHalf(), FUTEX_WAIT_PRIVATE, static_cast<uint32_t>(old | lockBits), nullptr, nullptr, 0);
   }
   void unlock() {
      if (updateChunks([](uintptr_t word) { return word & ~lockBits; }, std::memory_order_release) & sleepersBit)
         syscall(SYS_futex, chunksLowHalf(), FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
   }

   void resizeChunkArray(size_t targetChunkCount) { resizeChunkArray<false>(targetChunkCount); }

   void resizeImpl(size_t targetSize) {
      if (targetSize < inlinedChunks)
         return;
      assert(targetSize > size_);

      auto targetChunkSize = chunkCount(targetSize);
      auto curChunkSize = chunkCount(size_);
      if (targetChunkSize == curChunkSize)
         return;

      assert(curChunkSize < targetChunkSize);
      resizeChunkArray(targetChunkSize);

      for (size_t idx = curChunkSize; idx < targetChunkSize; ++idx) {
         chunks[idx] = allocateChunk(idx);
      }

      size_ = targetSize;
   }

   [[gnu::always_inline]] inline ElementType* resizeImplByOne() { return resizeImplByOne<false>(); }

   template <typename... Args>
   [[gnu::always_inline]] inline iterator emplace_back(Args&&... args) { return emplaceBack<false>(std::forward<Args>(args)...); }
   /// emplace_back while holding the list's lock: the only operation that may run then
   template <typename... Args>
   [[gnu::always_inline]] inline iterator lockedEmplaceBack(Args&&... args) { return emplaceBack<true>(std::forward<Args>(args)...); }

   [[nodiscard]] iterator begin() { return iterator(chunks, getInlinedChunk(), size_); }
   [[nodiscard]] iterator end() { return iterator(chunks, getInlinedChunk(), size_, size_); }
   [[nodiscard]] const_iterator begin() const { return const_iterator(chunks, getInlinedChunk(), size_); }
   [[nodiscard]] const_iterator end() const { return const_iterator(chunks, getInlinedChunk(), size_, size_); }

   ElementType& operator[](size_t idx) {
      assert(idx < size());
      auto iter = begin();
      iter += idx;
      return *iter;
   }

   bool operator==(const FastDeque& other) const {
      return size_ == other.size_ && chunks == other.chunks;
   }
};
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam, size_t inlinedChunksParam = 0>
class NonOwningFastDeque {
   public:
   using ElementType = ElementTypeParam;
   using OwningVariant = FastDeque<ElementType, inlinedChunksParam>;
   using PtrType = OwningVariant*;

   private:
   PtrType listPtr = nullptr;

   public:
   using Iterator = typename OwningVariant::iterator;
   using ConstIterator = typename OwningVariant::const_iterator;

   NonOwningFastDeque() = default;
   ~NonOwningFastDeque() = default;

   auto operator<=>(const NonOwningFastDeque&) const = default;

   void merge(OwningVariant& otherList) {
      assert(listPtr == nullptr);
      listPtr = &otherList;
   }
   void merge(const NonOwningFastDeque& otherList) {
      assert(listPtr == nullptr);
      listPtr = otherList.listPtr;
   }

   [[nodiscard]] size_t size() const { return listPtr->size(); }
   [[nodiscard]] bool empty() const { return listPtr->empty(); }

   [[nodiscard]] Iterator begin() { return listPtr->begin(); }
   [[nodiscard]] Iterator end() { return listPtr->end(); }
   [[nodiscard]] ConstIterator begin() const { return static_cast<const OwningVariant* const>(listPtr)->begin(); }
   [[nodiscard]] ConstIterator end() const { return static_cast<const OwningVariant* const>(listPtr)->end(); }
};
// ---------------------------------------------------------------------------------------------------
/// Either an owning FastDeque or a read-only reference to another one. The mode lives in bit 0 of the list's
/// `chunks` pointer (always free: heap chunk arrays and FastDeques are at least 8-byte aligned); a reference keeps
/// size_ at 0. Only an owning list accepts inserts (asserted), so emplace_back has no branch.
template <typename ElementTypeParam, size_t inlinedChunksParam>
class HybridFastDeque {
   public:
   using ElementType = ElementTypeParam;
   using OwningVariant = FastDeque<ElementType, inlinedChunksParam>;
   using Iterator = typename OwningVariant::iterator;
   using ConstIterator = typename OwningVariant::const_iterator;
   using iterator = Iterator;
   using const_iterator = ConstIterator;

   private:
   static constexpr uintptr_t referenceTag = 1;
   static_assert(alignof(OwningVariant) > referenceTag);

   OwningVariant list;

   [[nodiscard]] OwningVariant* referenced() const {
      return reinterpret_cast<OwningVariant*>(reinterpret_cast<uintptr_t>(list.chunks) & ~referenceTag);
   }
   /// Unbinds a reference and returns its target, nullptr for an owning list.
   OwningVariant* releaseReference() {
      if (!isReference()) return nullptr;
      auto* target = referenced();
      list.chunks = nullptr;
      return target;
   }
   HybridFastDeque(HybridFastDeque&& other, OwningVariant* target) noexcept : list(std::move(other.list)) {
      if (target) reference(*target);
   }

   public:
   HybridFastDeque() = default;
   HybridFastDeque(const HybridFastDeque&) = delete;
   // the reference is released before the list is moved: FastDeque's move ctor would write through a tagged chunks
   HybridFastDeque(HybridFastDeque&& other) noexcept : HybridFastDeque(std::move(other), other.releaseReference()) {}
   HybridFastDeque& operator=(const HybridFastDeque&) = delete;
   // with chunks reset and size_ 0, the list's own destructor has nothing to free
   ~HybridFastDeque() noexcept { releaseReference(); }

   // atomic: other threads may set the owning list's lock bits in the same word meanwhile
   [[nodiscard]] bool isReference() const {
      return reinterpret_cast<uintptr_t>(std::atomic_ref<ElementType**>(const_cast<ElementType**&>(list.chunks)).load(std::memory_order_relaxed)) & referenceTag;
   }

   /// The owning list's mutex (bits 1 and 2 of the same word); a reference takes no inserts, so it is never locked.
   void lock() {
      assert(!isReference());
      list.lock();
   }
   void unlock() { list.unlock(); }

   /// Turns an empty owning list into a reference to `target`.
   void reference(OwningVariant& target) {
      assert(!isReference() && list.empty() && list.chunks == nullptr);
      list.chunks = reinterpret_cast<ElementType**>(reinterpret_cast<uintptr_t>(&target) | referenceTag);
   }
   /// References `other`'s list, or what `other` references, so a reference never points at a reference.
   void reference(HybridFastDeque& other) {
      reference(other.isReference() ? *other.referenced() : other.list);
   }

   /// The list this one stands for: its own, or the referenced one. A later tree's Reference node merges that list
   /// (NonOwningFastDeque::merge), so the conversion resolves the reference.
   [[nodiscard]] OwningVariant& owner() { return isReference() ? *referenced() : list; }
   operator OwningVariant&() { return owner(); }

   [[nodiscard]] size_t size() const { return isReference() ? referenced()->size() : list.size(); }
   [[nodiscard]] bool empty() const { return size() == 0; }
   void reserve(size_t targetSize) { owner().reserve(targetSize); }

   [[nodiscard]] Iterator begin() { return isReference() ? referenced()->begin() : list.begin(); }
   [[nodiscard]] Iterator end() { return isReference() ? referenced()->end() : list.end(); }
   [[nodiscard]] ConstIterator begin() const { return isReference() ? std::as_const(*referenced()).begin() : list.begin(); }
   [[nodiscard]] ConstIterator end() const { return isReference() ? std::as_const(*referenced()).end() : list.end(); }

   template <typename... Args>
   [[gnu::always_inline]] inline Iterator emplace_back(Args&&... args) {
      assert(!isReference());
      return list.emplace_back(std::forward<Args>(args)...);
   }
   template <typename... Args>
   [[gnu::always_inline]] inline Iterator lockedEmplaceBack(Args&&... args) {
      assert(!isReference());
      return list.lockedEmplaceBack(std::forward<Args>(args)...);
   }

   ElementType& operator[](size_t idx) { return isReference() ? (*referenced())[idx] : list[idx]; }
};
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam>
using NonOwningFastDequeInlined = NonOwningFastDeque<ElementTypeParam, 1>;
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam>
using FastDequeInlined = FastDeque<ElementTypeParam, 1>;
// ---------------------------------------------------------------------------------------------------
template <typename ElementTypeParam>
using HybridFastDequeInlined = HybridFastDeque<ElementTypeParam, 1>;
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::infra::list
// ---------------------------------------------------------------------------------------------------
