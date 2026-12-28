#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
// ---------------------------------------------------------------------------------------------------
// Shape (from query yago_cyclic_Petal_9_31): root -> {A -> {A1, A2}, B}, all required by one iterator. Checks that
// beginAt(idx) returns the same tuple as idx increments from begin(). If B's offset were chained from A's own offset
// instead of the one reached by A's subtree, beginAt() would return wrong tuples or run past the end.
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeRegressionYagoCyclicPetal9_31, BeginAtMatchesIncrementalWalk) {
   IU iuRoot("root", schemac::Type::Integer());
   IU iuA("a", schemac::Type::Integer());
   IU iuA1("a1", schemac::Type::Integer());
   IU iuA2("a2", schemac::Type::Integer());
   IU iuB("b", schemac::Type::Integer());

   // Node ids depend on construction order, so read the root's id back. It is the only one needed: every node's PBEnum
   // enumerators (_root, _a, ...) are in FactorizedTable<rootId>'s scope.
   size_t rootId = 0;
   auto build = [&]() -> FTree {
      FNodeOwning root;
      root.addIUs(iuRoot);
      auto& A = root.addChild(); // first required child -- itself has required descendants
      A.addIUs(iuA);
      A.addChild().addIUs(iuA1); // first required grandchild
      A.addChild().addIUs(iuA2); // second required grandchild
      root.addChild().addIUs(iuB); // second required child -- a plain required leaf sibling of A
      rootId = root.getNodeId();

      FTree tree = FTree::fromNodes(std::move(root));
      tree.setComposedTree(false);
      tree.createIterator({iuRoot, iuA, iuA1, iuA2, iuB});
      return tree;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft;", rootId) << fw::endl();
                      out << fw::fmt("auto handleRoot = ft.push_back(FactorizedTable{0}::_root, Integer(1));", rootId) << fw::endl();
                      // a-row 0: 2 a1-rows x 3 a2-rows = 6 flat combinations
                      out << fw::fmt("auto handleA0 = ft.push_back(*handleRoot, FactorizedTable{0}::_a, Integer(10));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA0, FactorizedTable{0}::_a1, Integer(100));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA0, FactorizedTable{0}::_a1, Integer(101));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA0, FactorizedTable{0}::_a2, Integer(200));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA0, FactorizedTable{0}::_a2, Integer(201));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA0, FactorizedTable{0}::_a2, Integer(202));", rootId) << fw::endl();
                      // a-row 1: 1 a1-row x 1 a2-row = 1 flat combination
                      out << fw::fmt("auto handleA1 = ft.push_back(*handleRoot, FactorizedTable{0}::_a, Integer(11));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA1, FactorizedTable{0}::_a1, Integer(102));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleA1, FactorizedTable{0}::_a2, Integer(203));", rootId) << fw::endl();
                      // b: 3 rows, sibling of A directly under root
                      out << fw::fmt("ft.push_back(*handleRoot, FactorizedTable{0}::_b, Integer(1000));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleRoot, FactorizedTable{0}::_b, Integer(1001));", rootId) << fw::endl();
                      out << fw::fmt("ft.push_back(*handleRoot, FactorizedTable{0}::_b, Integer(1002));", rootId) << fw::endl();
                      // total: (6 + 1) a-subtree combinations * 3 b-rows = 21
                      out << fw::fmt("auto [elements, bounds] = FactorizedTable{0}::FactorizedIterator0::iterableSize(ft);", rootId) << fw::endl();
                      out << "assert_eq(elements, (size_t)21);" << fw::endl();
                      // Reference: the tuple at flat position idx, established purely by incrementing from
                      // begin() -- convention-independent, so this doesn't need to know beginAt()'s internal
                      // indexing order, only that it must agree with sequential iteration.
                      out << fw::fmt("std::vector<FactorizedTable{0}::FactorizedIterator0::reference> expected;", rootId) << fw::endl();
                      out << fw::fmt("auto walker = FactorizedTable{0}::FactorizedIterator0::begin(ft);", rootId) << fw::endl();
                      out << "for (size_t i = 0; i < elements; i++) {" << fw::endl();
                      out << "   expected.push_back(*walker);" << fw::endl();
                      out << "   ++walker;" << fw::endl();
                      out << "}" << fw::endl();
                      out << "bool allMatch = true;" << fw::endl();
                      out << "for (size_t idx = 0; idx < elements; idx++) {" << fw::endl();
                      out << fw::fmt("   auto direct = FactorizedTable{0}::FactorizedIterator0::beginAt(ft, idx, bounds);", rootId) << fw::endl();
                      out << "   if (!(*direct == expected[idx])) allMatch = false;" << fw::endl();
                      out << "}" << fw::endl();
                      out << "assert_true(allMatch);" << fw::endl();
                      out << "out_stream << \"BEGINAT_TEST_OK\" << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "BEGINAT_TEST_OK\n");
}
