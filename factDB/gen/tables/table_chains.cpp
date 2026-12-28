#include "factDB/gen/tables/table_chains.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/infra/types/RuntimeValue.hpp"
#include <filesystem>
#include <fstream>
// ---------------------------------------------------------------------------------------------------
namespace factDB::tables {
// ---------------------------------------------------------------------------------------------------
void ChainsBase::loadRelation(const std::string& path, char separator) {
   assert(!loaded);
   if (auto tblPath = path + ".tbl"; std::filesystem::exists(tblPath)) { // load .tbl file if exists
      BaseTable::readTblFile<Container>(tblPath, data);
   } else {
      std::ifstream in(path);
      while (in.peek() != EOF) {
         auto& newData = data.emplace_back();
         BaseTable::updateElem(newData.a(), in, separator, false);
         BaseTable::updateElem(newData.b(), in, separator, true);
      }
      in.close();
   }
   loaded = true;
}
// ---------------------------------------------------------------------------------------------------
RuntimeValue ChainsBase::get(size_t idx, const IU& iu) const {
   if ("a" == iu.column) {
      return data[idx].a().toRTV();
   } else if ("b" == iu.column) {
      return data[idx].b().toRTV();
   } else {
      unreachable();
   }
}
// ---------------------------------------------------------------------------------------------------
void ChainsBase::unloadRelation() {
   data.clear();
   loaded = false;
}
// ---------------------------------------------------------------------------------------------------
schemac::Table ChainsBase::genSchema(uint32_t id, std::string name) {
   std::vector<factDB::schemac::Column> cols = {
      {"a", schemac::Type::Integer()},
      {"b", schemac::Type::Integer()}};
   return {id, std::move(name), std::move(cols)};
}
// ---------------------------------------------------------------------------------------------------
schemac::Table chains0::genSchema() { return ChainsBase::genSchema(423, "chains0"); }
schemac::Table chains1::genSchema() { return ChainsBase::genSchema(424, "chains1"); }
schemac::Table chains2::genSchema() { return ChainsBase::genSchema(425, "chains2"); }
schemac::Table chains3::genSchema() { return ChainsBase::genSchema(426, "chains3"); }
schemac::Table chains4::genSchema() { return ChainsBase::genSchema(427, "chains4"); }
schemac::Table chains5::genSchema() { return ChainsBase::genSchema(428, "chains5"); }
schemac::Table chains6::genSchema() { return ChainsBase::genSchema(429, "chains6"); }
schemac::Table chains7::genSchema() { return ChainsBase::genSchema(430, "chains7"); }
// ---------------------------------------------------------------------------------------------------
void chains0::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains0, Container>(tblPath, separator); }
void chains1::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains1, Container>(tblPath, separator); }
void chains2::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains2, Container>(tblPath, separator); }
void chains3::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains3, Container>(tblPath, separator); }
void chains4::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains4, Container>(tblPath, separator); }
void chains5::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains5, Container>(tblPath, separator); }
void chains6::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains6, Container>(tblPath, separator); }
void chains7::genTblFiles(const std::string& tblPath, char separator) const { genTblFileImpl<chains7, Container>(tblPath, separator); }
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::tables
// ---------------------------------------------------------------------------------------------------
