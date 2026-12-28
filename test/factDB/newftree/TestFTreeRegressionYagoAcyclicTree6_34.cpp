#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
#include <optional>
// ---------------------------------------------------------------------------------------------------
// Shape (from query yago_acyclic_Tree_6_34): a view over root->{x, z} whose iterator requires x (a Persistent
// cursor) but not z, which is neither pinned nor on x's cursor chain. Checks that iteratedTupleSize_upper() still
// multiplies in z's list size: it must return 3, a walk that only follows x's chain returns 1.
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeRegressionYagoAcyclicTree6_34, ViewIteratedTupleSizeIncludesOffChainSibling) {
   IU iuRoot("root", schemac::Type::Integer());
   IU iuX("x", schemac::Type::Integer());
   IU iuZ("z", schemac::Type::Integer());
   IU iuLower("lower", schemac::Type::Integer());
   IU iuLowerChild("lowerchild", schemac::Type::Integer());

   // The harness resets node ids before build(), but their values depend on construction order, so read them back.
   // upperTree/lowerTree must outlive build(): tree220's FNodeReferencing nodes point into them, and genStruct walks
   // tree220 afterwards.
   std::optional<FTree> upperTreeStorage, lowerTreeStorage;
   size_t upperRootId = 0, lowerRootId = 0, viewRootId = 0;
   auto build = [&]() -> FTree {
      // upperTree: root -> {X, Z}, siblings, neither required by the merge below.
      FNodeOwning upperRoot;
      upperRoot.addIUs(iuRoot);
      upperRoot.addChild().addIUs(iuX);
      upperRoot.addChild().addIUs(iuZ);
      upperRootId = upperRoot.getNodeId();
      upperTreeStorage.emplace(FTree::fromNodes(std::move(upperRoot)));
      FTree& upperTree = *upperTreeStorage;
      upperTree.setComposedTree(false);

      // lowerTree: minimal 2-node tree (a single-node tree needs a TableScan), merged in below root.
      FNodeOwning lowerRoot;
      lowerRoot.addIUs(iuLower);
      lowerRoot.addChild().addIUs(iuLowerChild);
      lowerRootId = lowerRoot.getNodeId();
      lowerTreeStorage.emplace(FTree::fromNodes(std::move(lowerRoot)));
      FTree& lowerTree = *lowerTreeStorage;
      lowerTree.setComposedTree(false);

      // Merge requires only root's own IU -- X and Z both stay un-composedAvailable (not "flat").
      auto& upperIter = upperTree.createIterator({iuRoot});
      auto& lowerIter = lowerTree.createIterator({iuLower});
      FTree tree220;
      FTree::mergeTrees(tree220, upperIter, lowerIter, factDB::algebra::JoinMode::BottomInsert);
      tree220.setComposedTree(true); // a view
      viewRootId = tree220.getRootNode().getNodeId();

      // The query iterator requires X (Persistent) but not Z (a sibling off the cursor chain).
      tree220.createIterator({iuRoot, iuX});
      return tree220;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft0;", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleRoot = ft0.push_back(FactorizedTable{0}::_root, Integer(1));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_x, Integer(10));", upperRootId) << fw::endl();
                      // 3 z-rows under the one root row: the factor iteratedTupleSize_upper() must include.
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(100));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(101));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(102));", upperRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft3;", lowerRootId) << fw::endl();
                      out << fw::fmt("auto handleLower = ft3.push_back(FactorizedTable{0}::_lower, Integer(1000));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft3.push_back(*handleLower, FactorizedTable{0}::_lowerchild, Integer(2000));", lowerRootId) << fw::endl();

                      out << fw::fmt("auto upperIter = FactorizedTable{0}::FactorizedIterator0::begin(ft0);", upperRootId) << fw::endl();
                      out << fw::fmt("auto lowerIter = FactorizedTable{0}::FactorizedIterator0::begin(ft3);", lowerRootId) << fw::endl();
                      out << fw::fmt("FactorizedTable{0}::FactorizedIterator0 viewIter(upperIter, lowerIter);", viewRootId) << fw::endl();

                      out << "assert_eq(viewIter.iteratedTupleSize_upper(), (size_t)3);" << fw::endl();
                      out << "out_stream << \"VIEW_TUPLESIZE_TEST_OK\" << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "VIEW_TUPLESIZE_TEST_OK\n");
}
