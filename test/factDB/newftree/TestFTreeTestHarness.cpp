#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeTestHarness, TrivialRootChildPasses) {
   IU iuA("a", schemac::Type::Integer());
   IU iuB("b", schemac::Type::Integer());

   size_t rootId = 0;
   auto build = [&]() -> FTree {
      FNodeOwning rootNode;
      rootNode.addIUs(iuA);
      rootNode.addChild().addIUs(iuB);
      rootId = rootNode.getNodeId();
      FTree tree = FTree::fromNodes(std::move(rootNode));
      tree.setComposedTree(false);
      return tree;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft;", rootId) << fw::endl()
                          << fw::fmt("auto handleRoot = ft.push_back(FactorizedTable{0}::_a, Integer(1));", rootId) << fw::endl()
                          << "assert_eq(ft.size(), (size_t)0);" << fw::endl() // no complete tuple yet -- root row has no child
                          << fw::fmt("ft.push_back(*handleRoot, FactorizedTable{0}::_b, Integer(2));", rootId) << fw::endl()
                          << "assert_eq(ft.size(), (size_t)1);" << fw::endl()
                          << "out_stream << \"FTREE_TEST_MARKER:\" << ft.size() << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "FTREE_TEST_MARKER:1\n");
}
