#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
#include <optional>
// ---------------------------------------------------------------------------------------------------
// Shape (from query dblp_acyclic_203_16): a view merging root->upperleaf with lower->x->y; the view's iterator
// requires x, not y. So x has a Persistent cursor in the lower half, and y below it is reached by reference.
// y's cursor must be built from the view iterator's own member for x, not from upper/lower; a wrong construction
// does not compile, or leaves y's cursor default-constructed.
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeRegressionDblpAcyclic203_16, PersistentReferenceRootChildConstructsAndSizesCorrectly) {
   IU iuRoot("root", schemac::Type::Integer());
   IU iuUpperLeaf("upperleaf", schemac::Type::Integer());
   IU iuLower("lower", schemac::Type::Integer());
   IU iuX("x", schemac::Type::Integer());
   IU iuY("y", schemac::Type::Integer());

   // The input trees must outlive build(): the merged tree's FNodeReferencing nodes point into them, and
   // genStruct walks it after build() returns. So they are declared here and assigned inside build().
   std::optional<FTree> upperTreeStorage, lowerTreeStorage;
   size_t upperRootId = 0, lowerRootId = 0, viewRootId = 0;
   auto build = [&]() -> FTree {
      // Upper tree root -> upperleaf. Two nodes, because a single-node tree is generated from its TableScan, which a
      // hand-built tree lacks.
      FNodeOwning upperRoot;
      upperRoot.addIUs(iuRoot);
      upperRoot.addChild().addIUs(iuUpperLeaf);
      upperRootId = upperRoot.getNodeId();
      upperTreeStorage.emplace(FTree::fromNodes(std::move(upperRoot)));
      FTree& upperTree = *upperTreeStorage;
      upperTree.setComposedTree(false);

      // lowerTree: lower -> X -> Y. The merge requires only "lower", so X and Y are not composed-available and X becomes a
      // Reference node (FNodeReferencing) in the view.
      FNodeOwning lowerRoot;
      lowerRoot.addIUs(iuLower);
      auto& x = lowerRoot.addChild();
      x.addIUs(iuX);
      x.addChild().addIUs(iuY);
      lowerRootId = lowerRoot.getNodeId();
      lowerTreeStorage.emplace(FTree::fromNodes(std::move(lowerRoot)));
      FTree& lowerTree = *lowerTreeStorage;
      lowerTree.setComposedTree(false);

      auto& upperIter = upperTree.createIterator({iuRoot});
      auto& lowerIter = lowerTree.createIterator({iuLower});
      FTree tree;
      FTree::mergeTrees(tree, upperIter, lowerIter, factDB::algebra::JoinMode::BottomInsert);
      tree.setComposedTree(true);
      viewRootId = tree.getRootNode().getNodeId();

      // The query iterator requires X (not Y): X gets a Persistent cursor instead of a reference one.
      tree.createIterator({iuRoot, iuX});
      return tree;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft0;", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleRoot0 = ft0.push_back(FactorizedTable{0}::_root, Integer(1));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot0, FactorizedTable{0}::_upperleaf, Integer(1));", upperRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft2;", lowerRootId) << fw::endl();
                      out << fw::fmt("auto handleLower = ft2.push_back(FactorizedTable{0}::_lower, Integer(1000));", lowerRootId) << fw::endl();
                      // x-row 0: y has 3 rows
                      out << fw::fmt("auto handleX0 = ft2.push_back(*handleLower, FactorizedTable{0}::_x, Integer(10));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft2.push_back(*handleX0, FactorizedTable{0}::_y, Integer(100));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft2.push_back(*handleX0, FactorizedTable{0}::_y, Integer(101));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft2.push_back(*handleX0, FactorizedTable{0}::_y, Integer(102));", lowerRootId) << fw::endl();
                      // x-row 1: y has 2 rows
                      out << fw::fmt("auto handleX1 = ft2.push_back(*handleLower, FactorizedTable{0}::_x, Integer(11));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft2.push_back(*handleX1, FactorizedTable{0}::_y, Integer(200));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft2.push_back(*handleX1, FactorizedTable{0}::_y, Integer(201));", lowerRootId) << fw::endl();

                      out << fw::fmt("auto upperIter = FactorizedTable{0}::FactorizedIterator0::begin(ft0);", upperRootId) << fw::endl();
                      out << fw::fmt("auto lowerIter = FactorizedTable{0}::FactorizedIterator0::begin(ft2);", lowerRootId) << fw::endl();
                      out << fw::fmt("FactorizedTable{0}::FactorizedIterator0 viewIter(upperIter, lowerIter);", viewRootId) << fw::endl();

                      // Position x-row 0: y has 3 rows. iteratedTupleSize_lower() reads that count through X's fixed position.
                      out << "assert_eq(viewIter.iteratedTupleSize_lower(), (size_t)3);" << fw::endl();
                      // The size above does not use Y's own cursor (begin4()). Its constructor is compiled anyway, but RefCursor is
                      // default-constructible, so a wrong construction can compile: read through it explicitly.
                      out << "assert_true(std::get<1>(viewIter.begin4().element()) == Integer(100));" << fw::endl();
                      out << "++viewIter;" << fw::endl();
                      out << "assert_eq(viewIter.iteratedTupleSize_lower(), (size_t)2);" << fw::endl();
                      // After the increment, Y's cursor must be derived from X's new position.
                      out << "assert_true(std::get<1>(viewIter.begin4().element()) == Integer(200));" << fw::endl();
                      out << "++viewIter;" << fw::endl();
                      out << "assert_true(viewIter.isLast());" << fw::endl();
                      out << "out_stream << \"REFERENCE_ROOT_PERSISTENT_TEST_OK\" << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "REFERENCE_ROOT_PERSISTENT_TEST_OK\n");
}
