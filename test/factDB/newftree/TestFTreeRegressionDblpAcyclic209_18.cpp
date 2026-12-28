#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeTestHarness.hpp"
#include <optional>
// ---------------------------------------------------------------------------------------------------
// Shape (from query dblp_acyclic_209_18): a view (root -> {x, z} merged with a lower tree) whose iterator requires x
// (a Persistent cursor) is the upper half of a second merge. appendEmptyTree caches getiter<N>Ref() of x in
// HandleStorage, so it must return the cursor (refCursor()), not the element. Returning the element does not
// compile; the size() check confirms that the cached cursor is the right one.
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeRegressionDblpAcyclic209_18, ComposedTopTreeAppendEmptyTreeCachingCompilesAndReadsCorrectCursor) {
   IU iuRoot("root", schemac::Type::Integer());
   IU iuX("x", schemac::Type::Integer());
   IU iuZ("z", schemac::Type::Integer());
   IU iuLower("lower", schemac::Type::Integer());
   IU iuLowerChild("lowerchild", schemac::Type::Integer());
   IU iuOuterLower("outerlower", schemac::Type::Integer());
   IU iuOuterLowerChild("outerlowerchild", schemac::Type::Integer());

   // finalTree references all four trees (through FNodeReferencing), so they must outlive build().
   std::optional<FTree> upperTreeStorage, lowerTreeStorage, viewTreeStorage, outerLowerTreeStorage;
   size_t upperRootId = 0, lowerRootId = 0, viewRootId = 0, outerLowerRootId = 0, finalRootId = 0;
   auto build = [&]() -> FTree {
      // Inner merge's upper half: root -> {X, Z}, neither required by the inner merge.
      FNodeOwning upperRoot;
      upperRoot.addIUs(iuRoot);
      upperRoot.addChild().addIUs(iuX);
      upperRoot.addChild().addIUs(iuZ);
      upperRootId = upperRoot.getNodeId();
      upperTreeStorage.emplace(FTree::fromNodes(std::move(upperRoot)));
      FTree& upperTree = *upperTreeStorage;
      upperTree.setComposedTree(false);

      // Inner merge's lower half: minimal 2-node tree (avoids the single-node/TableScan assert).
      FNodeOwning lowerRoot;
      lowerRoot.addIUs(iuLower);
      lowerRoot.addChild().addIUs(iuLowerChild);
      lowerRootId = lowerRoot.getNodeId();
      lowerTreeStorage.emplace(FTree::fromNodes(std::move(lowerRoot)));
      FTree& lowerTree = *lowerTreeStorage;
      lowerTree.setComposedTree(false);

      // Inner merge requires only root -- X and Z both stay un-composedAvailable.
      auto& upperIter = upperTree.createIterator({iuRoot});
      auto& lowerIter = lowerTree.createIterator({iuLower});
      viewTreeStorage.emplace();
      FTree& viewTree = *viewTreeStorage;
      FTree::mergeTrees(viewTree, upperIter, lowerIter, factDB::algebra::JoinMode::BottomInsert);
      viewTree.setComposedTree(true);
      viewRootId = viewTree.getRootNode().getNodeId();

      // viewTree's query iterator requires X, which the inner merge does not: X is Persistent in viewTree. The same
      // iterator is the outer merge's upper iterator (finalTree.topIter), on which appendEmptyTree's caching is keyed.
      auto& vIter = viewTree.createIterator({iuRoot, iuX});

      // Outer merge's lower half: any second tree with an iterator.
      FNodeOwning outerLowerRoot;
      outerLowerRoot.addIUs(iuOuterLower);
      outerLowerRoot.addChild().addIUs(iuOuterLowerChild);
      outerLowerRootId = outerLowerRoot.getNodeId();
      outerLowerTreeStorage.emplace(FTree::fromNodes(std::move(outerLowerRoot)));
      FTree& outerLowerTree = *outerLowerTreeStorage;
      outerLowerTree.setComposedTree(false);
      auto& outerLowerIter = outerLowerTree.createIterator({iuOuterLower});

      // finalTree must not be composed: only then are HandleStorage, appendEmptyTree and insertAsChild generated.
      FTree finalTree;
      FTree::mergeTrees(finalTree, vIter, outerLowerIter, factDB::algebra::JoinMode::BottomInsert);
      finalTree.setComposedTree(false);
      finalRootId = finalTree.getRootNode().getNodeId();
      return finalTree;
   };

   std::string result;
   ASSERT_NO_THROW(result = runFTreeTest(build, [&](FileWriter& out) {
                      out << fw::fmt("FactorizedTable{0} ft0;", upperRootId) << fw::endl();
                      out << fw::fmt("auto handleRoot = ft0.push_back(FactorizedTable{0}::_root, Integer(1));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_x, Integer(10));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(100));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(101));", upperRootId) << fw::endl();
                      out << fw::fmt("ft0.push_back(*handleRoot, FactorizedTable{0}::_z, Integer(102));", upperRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft3;", lowerRootId) << fw::endl();
                      out << fw::fmt("auto handleLower = ft3.push_back(FactorizedTable{0}::_lower, Integer(1000));", lowerRootId) << fw::endl();
                      out << fw::fmt("ft3.push_back(*handleLower, FactorizedTable{0}::_lowerchild, Integer(2000));", lowerRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft7;", outerLowerRootId) << fw::endl();
                      out << fw::fmt("auto handleOuterLower = ft7.push_back(FactorizedTable{0}::_outerlower, Integer(5000));", outerLowerRootId) << fw::endl();
                      out << fw::fmt("ft7.push_back(*handleOuterLower, FactorizedTable{0}::_outerlowerchild, Integer(6000));", outerLowerRootId) << fw::endl();

                      out << fw::fmt("auto upperIter = FactorizedTable{0}::FactorizedIterator0::begin(ft0);", upperRootId) << fw::endl();
                      out << fw::fmt("auto lowerIter = FactorizedTable{0}::FactorizedIterator0::begin(ft3);", lowerRootId) << fw::endl();
                      out << fw::fmt("FactorizedTable{0}::FactorizedIterator0 viewIter(upperIter, lowerIter);", viewRootId) << fw::endl();
                      out << fw::fmt("auto outerLowerIter = FactorizedTable{0}::FactorizedIterator0::begin(ft7);", outerLowerRootId) << fw::endl();

                      out << fw::fmt("FactorizedTable{0} ft9;", finalRootId) << fw::endl();
                      out << fw::fmt("FactorizedTable{0}::HandleStorage hs;", finalRootId) << fw::endl();
                      // The call under test: compares and assigns hs.iter<N> for root (pinned in viewTree) and for X (Persistent) on
                      // every call.
                      out << fw::fmt("auto handleX = ft9.appendEmptyTree(viewIter, hs);", finalRootId) << fw::endl();
                      // insertAsChild takes the parent element, whatever holds it (here the append handle)
                      out << fw::fmt("ft9.insertAsChild(*handleX, outerLowerIter);", finalRootId) << fw::endl();

                      // root(1) * [ x(1) * outerlower(1)*outerlowerchild(1) ] * z(3) * [ lower(1)*lowerchild(1) ]
                      out << "assert_eq(ft9.size(), (size_t)3);" << fw::endl();
                      out << "out_stream << \"COMPOSED_TOP_TREE_APPENDEMPTYTREE_CACHING_TEST_OK\" << std::endl;" << fw::endl();
                   }));
   ASSERT_EQ(result, "COMPOSED_TOP_TREE_APPENDEMPTYTREE_CACHING_TEST_OK\n");
}
