// ---------------------------------------------------------------------------------------------------
#include "factDB/opt/QuerySignature.hpp"
#include "factDB/Database.hpp"
#include "factDB/algebra/JoinMode.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/opt/OptimizerRepresentationGenerator.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <sstream>
// ---------------------------------------------------------------------------------------------------
namespace factDB::opt {
// ---------------------------------------------------------------------------------------------------
bool QuerySignature::compareRelations(const QuerySignature::OptimizerRelationTuple& rel1, const QuerySignature::OptimizerRelationTuple& rel2) {
   // return true is rel1's id is smaller
   if (rel1.relation.relation != rel2.relation.relation)
      return rel1.relation.relation < rel2.relation.relation;
   // same relation used twice: sort by the used IUs
   return rel1.usedIUs.compareNumeric(rel2.usedIUs);
}
// ---------------------------------------------------------------------------------------------------
void QuerySignature::orderJoins() {
}
// ---------------------------------------------------------------------------------------------------
void QuerySignature::prepare(const algebra::Operator* /*op*/) {
}
// ---------------------------------------------------------------------------------------------------
std::string getJoinTypeAlias(algebra::JoinType joinType) {
   switch (joinType) {
      case algebra::JoinType::Inner: return "I";
      case algebra::JoinType::RightSemi: return "RS";
   }
   unreachable();
}
// ---------------------------------------------------------------------------------------------------
std::string QuerySignature::generateSignature() const {
   std::stringstream strStream;
   FileWriter ss(strStream, FileWriter::FinalNewlineEnum::NoFinalNewline);
   for (const auto& rel : relations)
      ss << rel.relation.relation << ",";
   return strStream.str();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::opt
// ---------------------------------------------------------------------------------------------------
