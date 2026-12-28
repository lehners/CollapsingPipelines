#include "test/factDB/newftree/util/FTreeConstructionHarness.hpp"
#include "factDB/config.h"
#include "factDB/infra/iu.hpp"
#include "factDB/queryc/CxxWrapper.hpp"
#include "factDB/queryc/QueryHandle.hpp"
#include "gtest/gtest.h"
#include <atomic>
#include <fstream>
#include <utility>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::test {
// ---------------------------------------------------------------------------------------------------
namespace {
// Path of a test's exported code, keyed by the gtest test name, so it stays inspectable and cannot collide with other
// tests. A test calling compileAndBuildExportedTree() twice would need a distinguishing suffix.
std::string testOutputPath() {
   const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
   return std::string(CURRENT_SRC_DIR "/factDB/gen/query/query_FTreeConstruction_") + info->test_suite_name() + "_" + info->name() + ".cpp";
}
} // namespace
// ---------------------------------------------------------------------------------------------------
FTree compileAndBuildExportedTree(const std::function<void(FileWriter&)>& body) {
   std::string path = testOutputPath();

   auto dir = std::filesystem::path(path).parent_path();
   if (!std::filesystem::exists(dir))
      std::filesystem::create_directories(dir);

   {
      std::ofstream stream(path, std::ofstream::trunc);
      if (stream.fail())
         throw std::runtime_error("FTreeConstructionHarness: unable to open " + path);
      FileWriter out(stream);
      out.addInclude("factDB/algebra/JoinMode.hpp")
            .addInclude("factDB/infra/Setting.hpp")
            .addInclude("factDB/infra/SettingParser.hpp")
            .addInclude("factDB/infra/iu.hpp")
            .addInclude("factDB/infra/util/HTVMode.hpp")
            .addInclude("factDB/newftree/FTree.hpp")
            .addInclude("factDB/schemac/Type.hpp")
         << fw::endl();

      // Tree construction reads the settings codegen.factorized.naiveMerge and .useHTV at runtime. CodegenFactorized.cpp,
      // which registers them, is not linked into this .so, so register them here. Only HTVMode::NONE is supported.
      out << "namespace {" << fw::endl()
          << "static constexpr auto htvModeParser = factDB::settinghelper::makeEnumParser(" << fw::endl()
          << "std::tuple{factDB::HTVMode::NONE, \"None\", 'N'}," << fw::endl()
          << "std::tuple{factDB::HTVMode::HTV, \"HTV\", 'H'}," << fw::endl()
          << "std::tuple{factDB::HTVMode::LAZY, \"LAZY\", 'L'});" << fw::endl()
          << "static factDB::Setting<bool> harnessNaiveMerge(\"codegen.factorized.naiveMerge\", false);" << fw::endl()
          << "static factDB::Setting<factDB::HTVMode> harnessUseHTV(\"codegen.factorized.useHTV\", factDB::HTVMode::NONE, &htvModeParser);" << fw::endl()
          << "} // namespace" << fw::endl();

      out.addFunctionHeader("factDB::FTree buildExportedTree()")
         << "using namespace factDB;" << fw::endl();
      body(out);
      out << "}" << fw::endl();
   }

   queryc::CxxCompiler compiler;
   auto handle = compiler.compile(path, false, false, queryc::CxxCompiler::RawHandleTag);
   auto buildExportedTree = handle.loadFunction<factDB::FTree (*)()>("buildExportedTree");
   FTree result = buildExportedTree();

   // The returned FTree's nodes carry vtable pointers into this .so, so it must not be dlclose()d while they live.
   // Keep the handle for the rest of the test process.
   static std::vector<queryc::RawHandle> keepAlive;
   keepAlive.push_back(std::move(handle));

   return result;
}
// ---------------------------------------------------------------------------------------------------
namespace {
bool sameIU(const IU& a, const IU& b) {
   return a.table == b.table && a.column == b.column && a.type == b.type;
}
// ---------------------------------------------------------------------------------------------------
bool sameNode(const FNode& a, const FNode& b) {
   if (a.getIUs().size() != b.getIUs().size())
      return false;
   for (size_t i = 0; i < a.getIUs().size(); i++)
      if (!sameIU(*a.getIUs()[i], *b.getIUs()[i]))
         return false;

   if (a.getChildren().size() != b.getChildren().size())
      return false;
   std::vector<bool> matched(b.getChildren().size(), false);
   for (auto& childA : a.getChildren()) {
      bool found = false;
      size_t idx = 0;
      for (auto& childB : b.getChildren()) {
         if (!matched[idx] && sameNode(*childA, *childB)) {
            matched[idx] = true;
            found = true;
            break;
         }
         idx++;
      }
      if (!found)
         return false;
   }
   return true;
}
} // namespace
// ---------------------------------------------------------------------------------------------------
bool ftreeStructurallyEqual(const FTree& a, const FTree& b) {
   return a.isComposedTree() == b.isComposedTree() && sameNode(a.getRootNode(), b.getRootNode());
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::test
