#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
std::vector<FWContainer> GenerateFTree::getRequiredHeaders() {
   std::vector<FWContainer> vec;
   vec.emplace_back("factDB/infra/list/ListBase.hpp");
   vec.emplace_back("factDB/infra/Types.hpp");
   return vec;
}
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genStruct(const FTree& tree, fw::FileWriter& out, std::unordered_set<const FTree*>& generatedTrees) {
   if (generatedTrees.contains(&tree))
      return;

   if (tree.wasMerged()) {
      genStruct(*tree.getTopTree(), out, generatedTrees);
      genStruct(*tree.getLowerTree(), out, generatedTrees);
   }
   generatedTrees.insert(&tree);
   auto& rootNode = tree.getRootNode();
   if (rootNode.getChildren().empty()) {
      genSingleNodeTree(tree, out);
   } else if (tree.isComposedTree()) {
      genView(tree, out);
   } else {
      genFTree(tree, out);
   }
}
// ---------------------------------------------------------------------------------------------------
