#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/visitors/CodegenFactorized.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra::visitors {
// ---------------------------------------------------------------------------------------------------
/// `-m CodegenFactorizedIR`: writes only the generated structs (no pipeline), for inspection. Reuses
/// CodegenFactorized's plan derivation; the file does not compile and is not registered for the build.
class CodegenFactorizedIR : public CodegenFactorized {
   protected:
   std::string execMode() override { return "CodegenFactorizedIR"; }

   public:
   explicit CodegenFactorizedIR(const Database& db, FileWriter& writer) : CodegenFactorized(db, writer) {}

   void addHeaders() override;
   void open() override;
   void close() override;

   // structs only: the pipeline visitors emit nothing instead of CodegenFactorized's pipeline code
   void visitProduce(const TableScan&) override {}
   void visitProduce(const InnerJoin&) override {}
   void visitProduce(const Print&) override {}
   void visitProduce(const Selection&) override {}
   void visitProduce(const Count&) override {}
   void visitProduce(const CrossProduct&) override {}

   void visitConsume(const ConsumeStage, const InnerJoin&, const Operator*) override {}
   void visitConsume(const ConsumeStage, const Print&, const Operator*) override {}
   void visitConsume(const ConsumeStage, const Selection&, const Operator*) override {}
   void visitConsume(const ConsumeStage, const Count&, const Operator*) override {}
   void visitConsume(const ConsumeStage, const CrossProduct&, const Operator*) override {}
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra::visitors
// ---------------------------------------------------------------------------------------------------
