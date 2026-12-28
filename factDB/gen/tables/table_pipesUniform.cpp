#include "factDB/gen/tables/table_pipesUniform.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/infra/types/RuntimeValue.hpp"
#include <filesystem>
#include <fstream>
/*---------------------------------------------------------------------------*/
namespace factDB::tables {
/*---------------------------------------------------------------------------*/
void pipesUniform::loadRelation(const std::string& path, char separator) {
   assert(!loaded);
   if (auto tblPath = path + ".tbl"; std::filesystem::exists(tblPath)) { // load .tbl file if exists
      readTblFile<Container>(tblPath, data);
   } else {
      std::ifstream in(path);
      while (in.peek() != EOF) {
         auto& newData = data.emplace_back();
         updateElem(newData.s(), in, separator, false);
         updateElem(newData.d(), in, separator, true);
      }
      in.close();
   }
   loaded = true;
}
/*---------------------------------------------------------------------------*/
void pipesUniform::unloadRelation() {
   data.clear();
   loaded = false;
}
/*---------------------------------------------------------------------------*/
RuntimeValue pipesUniform::get(size_t idx, const IU& iu) const {
   if ("s" == iu.column) {
      return data[idx].s().toRTV();
   } else if ("d" == iu.column) {
      return data[idx].d().toRTV();
   } else {
      unreachable();
   }
}
/*---------------------------------------------------------------------------*/
void pipesUniform::genTblFiles(const std::string& tblPath, char separator) const {
   genTblFileImpl<pipesUniform, Container>(tblPath, separator);
}
/*---------------------------------------------------------------------------*/
schemac::Table pipesUniform::genSchema() {
   std::vector<factDB::schemac::Column> cols = {
      {"s", schemac::Type::Integer()},
      {"d", schemac::Type::Integer()}};
   return {422, "pipesUniform", std::move(cols)};
}
/*---------------------------------------------------------------------------*/
factDB::BaseTable* create_pipesUniform() { return new pipesUniform(); }
/*---------------------------------------------------------------------------*/
void destroy_pipesUniform(factDB::BaseTable* ptr) { delete ptr; }
/*---------------------------------------------------------------------------*/
} // namespace factDB::tables
/*---------------------------------------------------------------------------*/
