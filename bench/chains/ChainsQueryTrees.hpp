#pragma once
// ---------------------------------------------------------------------------------------------------
#include "bench/chains/ChainsSpec.hpp"
#include "factDB/infra/IUSet.hpp"
#include <memory>
#include <string>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
class Database;
// ---------------------------------------------------------------------------------------------------
namespace algebra {
// ---------------------------------------------------------------------------------------------------
class Operator;
// ---------------------------------------------------------------------------------------------------
} // namespace algebra
// ---------------------------------------------------------------------------------------------------
namespace chains {
// ---------------------------------------------------------------------------------------------------
struct ChainsQuery {
   std::unique_ptr<algebra::Operator> tree;
   std::string queryname;
   /// The columns the root consumes: none for count(*), every column for the output variant.
   OrderedIUSet requiredColumns;
};
// ---------------------------------------------------------------------------------------------------
/// The algebra tree of a ChainsSpec, built without the optimizer so the build sides stay as specified:
/// `count(*)`, or with `output` a Print (the output sink, codegen.outputSink) over every column, or only over the
/// columns of the scans named in `sinkAliases` (then the query name ends in _cols_<aliases>).
ChainsQuery genChainsQuery(const Database& db, const ChainsSpec& spec, bool output, const std::vector<std::string>& sinkAliases = {});
// ---------------------------------------------------------------------------------------------------
} // namespace chains
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
