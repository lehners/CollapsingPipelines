#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
#include "factDB/config.h"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/FNode.hpp"
#include "factDB/newftree/gen/GenerateTree.hpp"
#include "factDB/queryc/CxxWrapper.hpp"
#include "factDB/queryc/PerformanceRecord.hpp"
#include "factDB/queryc/QueryHandle.hpp"
#include "factDB/util/DatabaseLoadUtil.hpp"
#include "gtest/gtest.h"
#include <filesystem>
#include <fstream>
#include <sstream>
// ---------------------------------------------------------------------------------------------------
namespace factDB::test {
// ---------------------------------------------------------------------------------------------------
namespace {
// Resets ids, builds the tree and emits its struct code directly onto `out`: FileWriter's operator<< for strings
// does not accept multi-line text, so the code cannot be generated once and spliced in.
void buildAndEmitStruct(const std::function<FTree()>& build, FileWriter& out) {
   // Tree construction reads codegen.factorized.useHTV (default HTV). Pin NONE, the mode the code is generated in
   // (gen::EmitState's default). This harness covers NONE only.
   auto tmpHtv = SettingBase::getSetting<HTVMode>("codegen.factorized.useHTV")->setTemporary(HTVMode::NONE);
   FNode::resetFNodeId();
   FTree tree = build();
   gen::EmitState state;
   gen::genStruct(state, tree, out);
}
} // namespace
// ---------------------------------------------------------------------------------------------------
std::string generateStructCode(const std::function<FTree()>& build) {
   std::ostringstream stream;
   FileWriter out(stream);
   buildAndEmitStruct(build, out);
   return stream.str();
}
// ---------------------------------------------------------------------------------------------------
namespace {
// Path of a test's generated code (gitignored, kept for inspection). Keyed by the gtest test name: the
// query<counter>.cpp scheme of non-pregenerated queries can collide between concurrent processes.
std::string testOutputPath(const std::string& prefix) {
   const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
   return std::string(CURRENT_SRC_DIR "/factDB/gen/query/query_") + prefix + "_" + info->test_suite_name() + "_" + info->name() + ".cpp";
}
} // namespace
// ---------------------------------------------------------------------------------------------------
std::string runFTreeTest(const std::function<FTree()>& build, const std::function<void(FileWriter&)>& interaction) {
   // simpler push_back signature (no thread-local `local()` indirection) -- irrelevant to what these
   // fixtures test, and this harness never runs anything in parallel.
   auto tmpTls = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->setTemporaryBool(false);

   auto db = DatabaseLoadUtil::genTestDB(); // only to satisfy query()'s Database& parameter, never read

   std::string path = testOutputPath("FTreeTest");
   auto dir = std::filesystem::path(path).parent_path();
   if (!std::filesystem::exists(dir))
      std::filesystem::create_directories(dir);

   {
      std::ofstream stream(path, std::ofstream::trunc);
      if (stream.fail())
         throw std::runtime_error("FTreeTestHarness: unable to open " + path);
      FileWriter out(stream);
      out.addInclude("factDB/Database.hpp")
            .addInclude("factDB/infra/list/ListBase.hpp")
            .addInclude("factDB/infra/Types.hpp")
            .addInclude("factDB/infra/util/Builtin.hpp")
            .addInclude("factDB/newftree/templates/ReferenceIterator.hpp")
            .addInclude("factDB/newftree/templates/NodeCursor.hpp")
            .addInclude("factDB/newftree/SingleNodeTree.hpp") // IteratorWrapper -- a view tree's ListType<N> for a merged-away node
            .addInclude("factDB/infra/util/Hash.hpp") // HashTuple -- InsertHandleStorage's cache map (GenInsertAsChild.cpp)
            .addInclude("factDB/queryc/PerformanceRecord.hpp")
            .addInclude("tbb/tbb.h") // iterableSize()/clearCachedIteratedTupleSize() use tbb::parallel_for
         << fw::endl()
         << "namespace factDB::generated {" << fw::endl();

      // build()'s side effects (e.g. capturing a node id into a variable interaction's own closure
      // reads) have already happened by the time control returns here, so interaction() below sees them.
      buildAndEmitStruct(build, out);

      out.addFunctionHeader("void query(factDB::Database &database, std::ostream& out_stream, queryc::PerformanceRecorderExecution recorder)")
         << "using namespace factDB::infra;" << fw::endl()
         << "using namespace factDB::assert;" << fw::endl();
      interaction(out);
      out << "}" << fw::endl()
          << "} // namespace factDB::generated" << fw::endl();
   }

   queryc::CxxCompiler compiler;
   compiler.useGtest(true); // assert_eq/assert_true (factDB/infra/util/Builtin.hpp) call EXPECT_EQ/EXPECT_TRUE
   // useCache = false: the path is reused across runs, so a cached .so could be stale.
   auto handle = compiler.compile(path, false, false, queryc::CxxCompiler::RawHandleTag);
   auto queryHandle = handle.loadQueryHandle();
   std::ostringstream captured;
   queryHandle(db, captured, queryc::PerformanceRecorderExecution{});
   return captured.str();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::test
