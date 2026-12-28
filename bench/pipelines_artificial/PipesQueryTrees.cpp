// ---------------------------------------------------------------------------------------------------
#include "bench/pipelines_artificial/PipesQueryTrees.hpp"
#include "bench/pipelines_artificial/PipesDataGen.hpp"
#include "factDB/algebra/Count.hpp"
#include "factDB/algebra/InnerJoin.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "fmt/format.h"
#include <factDB/infra/Expression.hpp>
#include <stdexcept>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
PipesQueryTrees::ReturnType PipesQueryTrees::genFanout(const Database& db, size_t joins, algebra::JoinMode mode) {
   if (joins == 0) throw std::runtime_error("pipes: the fan-out needs at least one sibling");

   const auto table = PipesDataGen::tableName;

   auto l = std::make_unique<algebra::TableScan>(db, table, "l");
   const IU* lastIU = l->collectIUs()[1];

   std::unique_ptr<algebra::Operator> probe = std::move(l);
   for (size_t i = 0; i != joins; ++i) {
      auto r = std::make_unique<algebra::TableScan>(db, table, fmt::format("r{}", i));
      auto nextIU = r->collectIUs()[1];
      auto jc = JoinConditionList::create(lastIU, nextIU);
      probe = std::make_unique<algebra::InnerJoin>(std::move(probe), std::move(r), std::move(jc), mode);
      lastIU = nextIU;
   }

   auto tree = std::make_unique<algebra::Count>(std::move(probe));

   return {std::move(tree), fmt::format("pipes_j{:02}", joins)};
}
// ---------------------------------------------------------------------------------------------------
