#pragma once // QueryImplementationGenerator.cpp(43:40)

#include "factDB/queryc/queryDispatcher/compiletime/QueryImplementationsMacro.hpp" // QueryImplementationGenerator.cpp(45:112)

namespace factDB::generated { // QueryImplementationGenerator.cpp(47:57)
enum Query { // QueryImplementationGenerator.cpp(48:40)
   dblp_acyclic_201_00 // QueryImplementationGenerator.cpp(49:72)
}; // QueryImplementationGenerator.cpp(50:30)

template <factDB::queryc::ExecutionMode execution, Query q> // QueryImplementationGenerator.cpp(52:87)
struct QuerySelector; // QueryImplementationGenerator.cpp(53:49)

// QUERY_IMPLEMENTATION(CodegenFlatpicb, dblp_acyclic_201_00); // QueryImplementationGenerator.cpp(56:144)
// QUERY_IMPLEMENTATION(CodegenFactorizedpicb, dblp_acyclic_201_00); // QueryImplementationGenerator.cpp(56:144)

inline std::vector<std::tuple<factDB::queryc::ExecutionMode, std::string, bool>> queries = {
   // QueryImplementationGenerator.cpp(59:120)
   {queryc::CodegenFlat, "dblp_acyclic_201_00", 30}, // QueryImplementationGenerator.cpp(61:138)
   {queryc::CodegenFactorized, "dblp_acyclic_201_00", 30}, // QueryImplementationGenerator.cpp(61:138)
}; // QueryImplementationGenerator.cpp(63:30)

} // namespace factDB::generated
