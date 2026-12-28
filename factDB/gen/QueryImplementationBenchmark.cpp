#include "factDB/queryc/queryDispatcher/compiletime/QueryImplementationBenchmark.hpp" // QueryImplementationGenerator.cpp(79:115)

namespace factDB::generated { // QueryImplementationGenerator.cpp(81:57)

void runBenchmarks(queryc::ExecutionMode execution, Database& db) { // QueryImplementationGenerator.cpp(83:95)
   auto qp = QueryProperties::fromCurrentSettings(); // QueryImplementationGenerator.cpp(84:77)
   if (execution == queryc::CodegenFlat && qp.getFlagUInt() == 30) benchmarkQuery<queryc::CodegenFlatpicb, dblp_acyclic_201_00>(db); // QueryImplementationGenerator.cpp(86:226)
   if (execution == queryc::CodegenFactorized && qp.getFlagUInt() == 30) benchmarkQuery<queryc::CodegenFactorizedpicb, dblp_acyclic_201_00>(db); // QueryImplementationGenerator.cpp(86:226)
} // QueryImplementationGenerator.cpp(87:29)
} // namespace factDB::generated
