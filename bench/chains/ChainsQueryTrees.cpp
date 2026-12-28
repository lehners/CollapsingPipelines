// ---------------------------------------------------------------------------------------------------
#include "bench/chains/ChainsQueryTrees.hpp"
#include "bench/chains/ChainsDataGen.hpp"
#include "factDB/algebra/Count.hpp"
#include "factDB/algebra/InnerJoin.hpp"
#include "factDB/algebra/Print.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "factDB/infra/iu.hpp"
#include "fmt/format.h"
#include <algorithm>
#include <factDB/infra/Expression.hpp>
// ---------------------------------------------------------------------------------------------------
namespace factDB::chains {
// ---------------------------------------------------------------------------------------------------
ChainsQuery genChainsQuery(const Database& db, const ChainsSpec& spec, bool output, const std::vector<std::string>& sinkAliases) {
   auto b = std::make_unique<algebra::TableScan>(db, ChainsDataGen::tableName(1), "b");
   auto s = std::make_unique<algebra::TableScan>(db, ChainsDataGen::tableName(0), "s");
   const IU* sKey = s->collectIUs()[0];
   const IU* sharedKey = s->collectIUs()[1];
   const IU* chainColumn = b->collectIUs()[1];
   auto jc = JoinConditionList::create(b->collectIUs()[0], s->collectIUs()[1]);
   // B is the build side either way; as a bottom-insert it also forms the upper part, S inserted below each match.
   const auto firstMode = spec.bottomInsert ? algebra::JoinMode::BottomInsert : algebra::JoinMode::TopInsert;
   std::unique_ptr<algebra::Operator> acc = std::make_unique<algebra::InnerJoin>(std::move(b), std::move(s), std::move(jc), firstMode);

   for (size_t i = 0; i != spec.joins.size(); ++i) {
      const auto& join = spec.joins[i];
      auto j = std::make_unique<algebra::TableScan>(db, ChainsDataGen::tableName(2 + i), fmt::format("j{}", i));
      const IU* key = sKey;
      if (join.onChain) key = chainColumn;
      if (join.onSharedKey) key = sharedKey;
      const IU* jKey = j->collectIUs()[0];
      if (join.mode == algebra::JoinMode::TopInsert && join.rightDeep) {
         acc = std::make_unique<algebra::InnerJoin>(std::move(j), std::move(acc), JoinConditionList::create(jKey, key), algebra::JoinMode::TopInsert);
      } else if (join.mode == algebra::JoinMode::TopInsert) {
         acc = std::make_unique<algebra::InnerJoin>(std::move(acc), std::move(j), JoinConditionList::create(key, jKey), algebra::JoinMode::TopInsert);
      } else {
         acc = std::make_unique<algebra::InnerJoin>(std::move(j), std::move(acc), JoinConditionList::create(jKey, key), algebra::JoinMode::BottomInsert);
      }
   }

   ChainsQuery result;
   result.queryname = spec.queryName();
   if (output) {
      for (const IU* iu : acc->collectIUs())
         if (sinkAliases.empty() || std::ranges::find(sinkAliases, iu->table) != sinkAliases.end())
            result.requiredColumns.push_back(iu);
      for (const auto& alias : sinkAliases)
         result.queryname += (&alias == &sinkAliases.front() ? "_cols_" : "_") + alias;
      result.tree = std::make_unique<algebra::Print>(std::move(acc));
   } else {
      result.tree = std::make_unique<algebra::Count>(std::move(acc));
   }
   return result;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::chains
// ---------------------------------------------------------------------------------------------------
