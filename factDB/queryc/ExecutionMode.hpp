#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/SettingParser.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::queryc {
// ---------------------------------------------------------------------------------------------------
enum ExecutionMode {
   CodegenFlat,
   CodegenFactorized,
   CodegenFactorizedNaive,
   /// Writes only the structs of the generator in newftree/gen (no pipeline), for inspection. Not compilable;
   /// its own mode, so the output lands in a separate file.
   CodegenFactorizedIR,
   Materialized,
   PushModel,
   Graphviz,
   FactorizationGain,
   FTreeComposition,
   /// Prints `FTree::printConstruction()` for a real query's FTree: C++ that rebuilds it, the starting point of a
   /// hand-built regression fixture (FTreeConstruction.hpp).
   FTreeConstruction,
   FTreeDifference,
   FTreePredecessorDifference,
   Costs,
   FlatSizes,
   SQL,
   UmbraLocal,
   UmbraServer
};
// ---------------------------------------------------------------------------------------------------
static constexpr auto executionModeParser = settinghelper::makeEnumParser(
   std::tuple{CodegenFlat, "CodegenFlat", 'c'},
   std::tuple{CodegenFactorized, "CodegenFactorized", 'f'},
   std::tuple{CodegenFactorizedNaive, "CodegenFactorized", 'n'},
   std::tuple{CodegenFactorizedIR, "CodegenFactorizedIR", 'I'},
   std::tuple{Materialized, "Materialized", 'm'},
   std::tuple{PushModel, "PushModel", 'p'},
   std::tuple{Graphviz, "Graphviz", 'g'},
   std::tuple{FactorizationGain, "FactorizationGain", 'i'},
   std::tuple{FTreeComposition, "FTreeComposition", 'b'},
   std::tuple{FTreeConstruction, "FTreeConstruction", 't'},
   std::tuple{FTreeDifference, "FTreeDifference", 'd'},
   std::tuple{FTreePredecessorDifference, "FTreePredecessorDifference", 'r'},
   std::tuple{Costs, "Costs", 'C'},
   std::tuple{FlatSizes, "FlatSizes", 'v'},
   std::tuple{SQL, "SQL", 's'},
   std::tuple{UmbraLocal, "UmbraLocal", 'u'},
   std::tuple{UmbraServer, "UmbraServer", 'z'});
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::queryc
// ---------------------------------------------------------------------------------------------------
