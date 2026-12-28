#pragma once
// ---------------------------------------------------------------------------------------------------
// Define TRACE_ALLOCATIONS to count the allocated bytes.
// ---------------------------------------------------------------------------------------------------
#include "tbb/scalable_allocator.h"
#include <atomic>
// ---------------------------------------------------------------------------------------------------
#ifdef TRACE_ALLOCATIONS
// ---------------------------------------------------------------------------------------------------
struct TraceAllocations {
   std::atomic<size_t> global_alloc{0};
   std::atomic<size_t> tbb_alloc{0};
   std::atomic<size_t> tbb_free{0};

   static void report();
   static void start();
   static void end(const std::string& queryname);
   static size_t getAllocations() {
      auto& t = tracker();
      return t.global_alloc.load() + t.tbb_alloc.load();
   }

   static TraceAllocations& tracker();

   static void* calloc(size_t num, size_t size) {
      tracker().global_alloc += num * size;
      return std::calloc(num, size);
   }
};
// ---------------------------------------------------------------------------------------------------
inline void* operator new(size_t size) {
   TraceAllocations::tracker().global_alloc += size;
   return std::malloc(size);
}
// ---------------------------------------------------------------------------------------------------
inline void operator delete(void* ptr) {
   return std::free(ptr);
}
// ---------------------------------------------------------------------------------------------------
inline void operator delete(void* ptr, size_t) {
   return std::free(ptr);
}
// ---------------------------------------------------------------------------------------------------
template <typename T>
struct TracingAllocator : public tbb::scalable_allocator<T> {
   using Base = tbb::scalable_allocator<T>;
   using value_type = T;

   template <typename U>
   struct rebind {
      using other = TracingAllocator<U>;
   };

   T* allocate(size_t n) {
      TraceAllocations::tracker().tbb_alloc += n * sizeof(T);
      return Base::allocate(n);
   }

   void deallocate(T* p, size_t n) {
      TraceAllocations::tracker().tbb_free += n * sizeof(T);
      Base::deallocate(p, n);
   }
};
// ---------------------------------------------------------------------------------------------------
#else
// ---------------------------------------------------------------------------------------------------
struct TraceAllocations {
   static void report() {}
   static void start() {}
   static void end(const std::string& /*queryname*/) {}
   static size_t getAllocations() { return 0; }

   static void* calloc(size_t num, size_t size) {
      return std::calloc(num, size);
   }
};
// ---------------------------------------------------------------------------------------------------
template <typename T>
using TracingAllocator = tbb::scalable_allocator<T>;
// ---------------------------------------------------------------------------------------------------
#endif
// ---------------------------------------------------------------------------------------------------