#include "factDB/infra/iu.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/schemac/Type.hpp"
#include "gtest/gtest.h"
#include "test/factDB/newftree/util/FTreeConstructionHarness.hpp"
#include <memory>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::test;
// ---------------------------------------------------------------------------------------------------
// Round trip of FTree::printConstruction(): export a fixture, compile and run the code, and compare the rebuilt tree
// with ftreeStructurallyEqual(). The unique_ptr is needed because FTree has no move assignment, and ASSERT_NO_THROW
// can only assign to an existing variable.
static std::unique_ptr<FTree> roundTrip(const FTree& tree) {
   return std::make_unique<FTree>(compileAndBuildExportedTree([&](FileWriter& out) { tree.printConstruction(out); }));
}
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeConstructionExporter, LeafTree) {
   IU iuA("a", schemac::Type::Integer());
   IU iuB("b", schemac::Type::Varchar(20));

   FNodeOwning rootNode;
   rootNode.addIUs(iuA);
   [[maybe_unused]] auto& bChild = rootNode.addChild().addIUs(iuB);
   FTree tree = FTree::fromNodes(std::move(rootNode));
   tree.setComposedTree(false);

   std::unique_ptr<FTree> reconstructed;
   ASSERT_NO_THROW(reconstructed = roundTrip(tree));
   ASSERT_TRUE(ftreeStructurallyEqual(tree, *reconstructed));
}
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeConstructionExporter, LeafTreeWithSiblingsAndGrandchild) {
   IU iuA("A", schemac::Type::Integer());
   IU iuB("B", schemac::Type::Integer());
   IU iuC("C", schemac::Type::Integer());
   IU iuD("D", schemac::Type::Integer());

   FNodeOwning rootNode;
   rootNode.addIUs(iuA);
   [[maybe_unused]] auto& bChild = rootNode.addChild().addIUs(iuB);
   [[maybe_unused]] auto& cChild = bChild.addChild().addIUs(iuC);
   [[maybe_unused]] auto& dChild = rootNode.addChild().addIUs(iuD);
   FTree tree = FTree::fromNodes(std::move(rootNode));
   tree.setComposedTree(false);

   std::unique_ptr<FTree> reconstructed;
   ASSERT_NO_THROW(reconstructed = roundTrip(tree));
   ASSERT_TRUE(ftreeStructurallyEqual(tree, *reconstructed));
}
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeConstructionExporter, MergedTreeTopInsert) {
   IU iuA("A", schemac::Type::Integer());
   IU iuB("B", schemac::Type::Integer());
   IU iuR("R", schemac::Type::Integer());

   FNodeOwning leftRoot;
   leftRoot.addIUs(iuA);
   [[maybe_unused]] auto& bChild = leftRoot.addChild().addIUs(iuB);
   FTree treeLeft = FTree::fromNodes(std::move(leftRoot));
   treeLeft.setComposedTree(false);

   FNodeOwning rightRoot;
   rightRoot.addIUs(iuR);
   FTree treeRight = FTree::fromNodes(std::move(rightRoot));
   treeRight.setComposedTree(false);

   auto iterLeft = treeLeft.createIterator(iuA);
   auto iterRight = treeRight.createIterator(iuR);
   FTree merged;
   FTree::mergeTrees(merged, iterLeft, iterRight, factDB::algebra::JoinMode::TopInsert);
   merged.setComposedTree(false);

   std::unique_ptr<FTree> reconstructed;
   ASSERT_NO_THROW(reconstructed = roundTrip(merged));
   ASSERT_TRUE(ftreeStructurallyEqual(merged, *reconstructed));
}
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeConstructionExporter, MergedTreeBottomInsert) {
   IU iuA("A", schemac::Type::Integer());
   IU iuB("B", schemac::Type::Integer());
   IU iuR("R", schemac::Type::Integer());

   FNodeOwning leftRoot;
   leftRoot.addIUs(iuA);
   [[maybe_unused]] auto& bChild = leftRoot.addChild().addIUs(iuB);
   FTree treeLeft = FTree::fromNodes(std::move(leftRoot));
   treeLeft.setComposedTree(false);

   FNodeOwning rightRoot;
   rightRoot.addIUs(iuR);
   FTree treeRight = FTree::fromNodes(std::move(rightRoot));
   treeRight.setComposedTree(false);

   auto iterLeft = treeLeft.createIterator(iuA);
   auto iterRight = treeRight.createIterator(iuR);
   FTree merged;
   FTree::mergeTrees(merged, iterLeft, iterRight, factDB::algebra::JoinMode::BottomInsert);
   merged.setComposedTree(false);

   std::unique_ptr<FTree> reconstructed;
   ASSERT_NO_THROW(reconstructed = roundTrip(merged));
   ASSERT_TRUE(ftreeStructurallyEqual(merged, *reconstructed));
}
// ---------------------------------------------------------------------------------------------------
TEST(TestFTreeConstructionExporter, TableQualifiedIU) {
   IU iuA(std::string_view("t"), "a", schemac::Type::Integer());

   FNodeOwning rootNode;
   rootNode.addIUs(iuA);
   FTree tree = FTree::fromNodes(std::move(rootNode));
   tree.setComposedTree(false);

   std::unique_ptr<FTree> reconstructed;
   ASSERT_NO_THROW(reconstructed = roundTrip(tree));
   ASSERT_TRUE(ftreeStructurallyEqual(tree, *reconstructed));
}
