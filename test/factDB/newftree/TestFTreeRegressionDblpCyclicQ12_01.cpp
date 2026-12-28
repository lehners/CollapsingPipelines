#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
#include <optional>
// ---------------------------------------------------------------------------------------------------
// Shape (from queries dblp_cyclic_q12_01 and dblp_acyclic_215_01): a view over root->p1->p2->leafa whose iterator
// requires p1 and p2, which the merge does not, giving two chained Persistent cursors. Checks that the size counts
// only leafa at the current (p1, p2) -- enumerating p2's rows again gives 5 instead of 3 -- and that ++ carries from
// p2 into p1, restarting p2 under p1's new position.
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeRegressionDblpCyclicQ12_01, ChainedPersistentCursorSizeAndIncrement) {
   IU iuRoot("root", schemac::Type::Integer());
   IU iuP1("p1", schemac::Type::Integer());
   IU iuP2("p2", schemac::Type::Integer());
   IU iuLeafA("leafa", schemac::Type::Integer());
   IU iuLower("lower", schemac::Type::Integer());
   IU iuLowerChild("lowerchild", schemac::Type::Integer());

   // The input trees must outlive build(): the merged tree's FNodeReferencing nodes point into them, and genStruct
   // walks it after build() returns.
   std::optional<FTree> upperTreeStorage, lowerTreeStorage;
   size_t upperRootId = 0, lowerRootId = 0, viewRootId = 0;
   auto build = [&]() -> FTree {
      // upperTree: root -> P1 -> P2 -> leafA. The merge requires neither P1 nor P2.
      FNodeOwning upperRoot;
      upperRoot.addIUs(iuRoot);
      auto& p1 = upperRoot.addChild();
      p1.addIUs(iuP1);
      auto& p2 = p1.addChild();
      p2.addIUs(iuP2);
      p2.addChild().addIUs(iuLeafA);
      upperRootId = upperRoot.getNodeId();
      upperTreeStorage.emplace(FTree::fromNodes(std::move(upperRoot)));
      FTree& upperTree = *upperTreeStorage;
      upperTree.setComposedTree(false);

      // lowerTree: minimal 2-node tree (avoids the single-node/TableScan assert), merged in below root.
      FNodeOwning lowerRoot;
      lowerRoot.addIUs(iuLower);
      lowerRoot.addChild().addIUs(iuLowerChild);
      lowerRootId = lowerRoot.getNodeId();
      lowerTreeStorage.emplace(FTree::fromNodes(std::move(lowerRoot)));
      FTree& lowerTree = *lowerTreeStorage;
      lowerTree.setComposedTree(false);

      // Merge requires only root's own IU -- P1 and P2 both stay un-composedAvailable.
      auto& upperIter = upperTree.createIterator({iuRoot});
      auto& lowerIter = lowerTree.createIterator({iuLower});
      FTree tree;
      FTree::mergeTrees(tree, upperIter, lowerIter, factDB::algebra::JoinMode::BottomInsert);
      tree.setComposedTree(true);
      viewRootId = tree.getRootNode().getNodeId();

      // The query iterator requires P1 and P2: P1 is the outer Persistent cursor (its parent root is pinned), P2 is chained
      // below it.
      tree.createIterator({iuRoot, iuP1, iuP2});
      return tree;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft0;", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleRoot = ft0.push_back(FactorizedTable{0}::_root, Integer(1));", upperRootId) << fw::endl();
                      // p1-row 0: p2 has 2 rows (3 and 2 leafa rows respectively)
                      out << fw::fmt("auto handleP1_0 = ft0.push_back(*handleRoot, FactorizedTable{0}::_p1, Integer(10));", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleP2_00 = ft0.push_back(*handleP1_0, FactorizedTable{0}::_p2, Integer(100));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_00, FactorizedTable{0}::_leafa, Integer(1000));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_00, FactorizedTable{0}::_leafa, Integer(1001));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_00, FactorizedTable{0}::_leafa, Integer(1002));", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleP2_01 = ft0.push_back(*handleP1_0, FactorizedTable{0}::_p2, Integer(101));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_01, FactorizedTable{0}::_leafa, Integer(2000));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_01, FactorizedTable{0}::_leafa, Integer(2001));", upperRootId) << fw::endl();
                      // p1-row 1: p2 has 1 row (4 leafa rows)
                      out << fw::fmt("auto handleP1_1 = ft0.push_back(*handleRoot, FactorizedTable{0}::_p1, Integer(11));", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleP2_10 = ft0.push_back(*handleP1_1, FactorizedTable{0}::_p2, Integer(102));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_10, FactorizedTable{0}::_leafa, Integer(3000));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_10, FactorizedTable{0}::_leafa, Integer(3001));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_10, FactorizedTable{0}::_leafa, Integer(3002));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleP2_10, FactorizedTable{0}::_leafa, Integer(3003));", upperRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft3;", lowerRootId) << fw::endl();
                      out << fw::fmt("auto handleLower = ft3.push_back(FactorizedTable{0}::_lower, Integer(1000));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft3.push_back(*handleLower, FactorizedTable{0}::_lowerchild, Integer(2000));", lowerRootId) << fw::endl();

                      out << fw::fmt("auto upperIter = FactorizedTable{0}::FactorizedIterator0::begin(ft0);", upperRootId) << fw::endl();
                      out << fw::fmt("auto lowerIter = FactorizedTable{0}::FactorizedIterator0::begin(ft3);", lowerRootId) << fw::endl();
                      out << fw::fmt("FactorizedTable{0}::FactorizedIterator0 viewIter(upperIter, lowerIter);", viewRootId) << fw::endl();

                      // Position (p1_0, p2_00): leafa has 3 rows, read through p2's fixed position. Enumerating p2's rows would give
                      // 3+2=5.
                      out << "assert_eq(viewIter.iteratedTupleSize_upper(), (size_t)3);" << fw::endl();
                      // ++ within the same p1 row: (p1_0, p2_01), leafa has 2 rows -- no carry needed, just
                      // p2's own cursor stepping.
                      out << "++viewIter;" << fw::endl();
                      out << "assert_eq(viewIter.iteratedTupleSize_upper(), (size_t)2);" << fw::endl();
                      // ++ carries: p2 is exhausted under p1_0, so p1 steps to p1_1 and p2 restarts under it. leafa has 4 rows there.
                      out << "++viewIter;" << fw::endl();
                      out << "assert_eq(viewIter.iteratedTupleSize_upper(), (size_t)4);" << fw::endl();
                      // ++ again: both p1 and p2 exhausted -- the whole iterator is done.
                      out << "++viewIter;" << fw::endl();
                      out << "assert_true(viewIter.isLast());" << fw::endl();
                      out << "out_stream << \"CHAINED_PERSISTENT_TEST_OK\" << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "CHAINED_PERSISTENT_TEST_OK\n");
}
