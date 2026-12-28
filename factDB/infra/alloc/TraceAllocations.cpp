// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/alloc/TraceAllocations.hpp"
#include <iostream>
// ---------------------------------------------------------------------------------------------------
#ifdef TRACE_ALLOCATIONS
// ---------------------------------------------------------------------------------------------------
TraceAllocations& TraceAllocations::tracker() {
   static TraceAllocations t;
   return t;
}
// ---------------------------------------------------------------------------------------------------
void TraceAllocations::report() {
   auto& t = TraceAllocations::tracker();
   std::cout << "malloc, tbb : " << t.global_alloc.load() << " bytes, " << t.tbb_alloc.load() << " bytes" << std::endl;
}
// ---------------------------------------------------------------------------------------------------
void TraceAllocations::start() {
   auto& t = TraceAllocations::tracker();
   t.global_alloc = 0;
   t.tbb_alloc = 0;
   t.tbb_free = 0;
}
// ---------------------------------------------------------------------------------------------------
void TraceAllocations::end(const std::string& queryname) {
   std::cout << queryname << ":" << std::endl;
   report();
}
// ---------------------------------------------------------------------------------------------------
#endif
// ---------------------------------------------------------------------------------------------------