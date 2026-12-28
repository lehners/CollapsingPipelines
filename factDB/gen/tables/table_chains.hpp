#pragma once
/*---------------------------------------------------------------------------*/
#include "factDB/newftree/SingleNodeTree.hpp"
#include "factDB/schemac/BaseTable.hpp"
#include "factDB/schemac/Table.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::tables {
// ---------------------------------------------------------------------------------------------------
/// The relations of the chain microbenchmark (bench/chains/): two integer columns each, chains0..7 differing only in
/// name and schema id.
struct ChainsBase : public BaseTable {
   enum Columns { a,
                  b };

   struct Container {
      using SingleNodeTreeType = SingleNodeTree<Integer, Integer>;
      SingleNodeTreeType::ElementTuple tuple;
      decltype(auto) a(this auto&& self) { return std::get<0>(self.tuple); }
      decltype(auto) b(this auto&& self) { return std::get<1>(self.tuple); }

      auto toFIterator() const { return SingleNodeTreeType::DefaultIterator(tuple); }
   };

   std::vector<Container> data;

   ~ChainsBase() override = default;
   void loadRelation(const std::string& in, char separator) override;
   void unloadRelation() override;
   size_t size() const override { return data.size(); }
   RuntimeValue get(size_t idx, const IU& iu) const override;

   protected:
   static schemac::Table genSchema(uint32_t id, std::string name);
};
// ---------------------------------------------------------------------------------------------------
struct chains0 final : public ChainsBase {
   std::string_view name() const override { return "chains0"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains1 final : public ChainsBase {
   std::string_view name() const override { return "chains1"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains2 final : public ChainsBase {
   std::string_view name() const override { return "chains2"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains3 final : public ChainsBase {
   std::string_view name() const override { return "chains3"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains4 final : public ChainsBase {
   std::string_view name() const override { return "chains4"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains5 final : public ChainsBase {
   std::string_view name() const override { return "chains5"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains6 final : public ChainsBase {
   std::string_view name() const override { return "chains6"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
struct chains7 final : public ChainsBase {
   std::string_view name() const override { return "chains7"; }
   void genTblFiles(const std::string& tblPath, char separator) const override;
   static schemac::Table genSchema();
};
// ---------------------------------------------------------------------------------------------------
inline factDB::BaseTable* create_chains0() { return new chains0; }
inline factDB::BaseTable* create_chains1() { return new chains1; }
inline factDB::BaseTable* create_chains2() { return new chains2; }
inline factDB::BaseTable* create_chains3() { return new chains3; }
inline factDB::BaseTable* create_chains4() { return new chains4; }
inline factDB::BaseTable* create_chains5() { return new chains5; }
inline factDB::BaseTable* create_chains6() { return new chains6; }
inline factDB::BaseTable* create_chains7() { return new chains7; }
// ---------------------------------------------------------------------------------------------------
inline void destroy_chains0(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains1(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains2(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains3(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains4(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains5(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains6(const factDB::BaseTable* ptr) { delete ptr; }
inline void destroy_chains7(const factDB::BaseTable* ptr) { delete ptr; }
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::tables
// ---------------------------------------------------------------------------------------------------
