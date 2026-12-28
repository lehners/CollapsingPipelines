#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/fnode/AppendEmptyTree.hpp"
#include "factDB/newftree/generator/fnode/AppendEmptyTreeHTV.hpp"
#include "factDB/newftree/generator/fnode/Graphviz.hpp"
#include "factDB/newftree/generator/fnode/HandleStorage.hpp"
#include "factDB/newftree/generator/fnode/InsertAsChild.hpp"
#include "factDB/newftree/generator/fnode/InsertAsChildHTV.hpp"
#include "factDB/newftree/generator/fnode/InsertAsChildHTVLazy.hpp"
#include "factDB/newftree/generator/fnode/InsertHandleStorage.hpp"
#include "factDB/newftree/generator/fnode/ListTypes.hpp"
#include "factDB/newftree/generator/fnode/Print.hpp"
#include "factDB/newftree/generator/fnode/PrintGraphviz.hpp"
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/fnode/Reserve.hpp"
#include "factDB/newftree/generator/fnode/Size.hpp"
#include "factDB/newftree/generator/fnode/Statistics.hpp"
#include "factDB/newftree/generator/iterator/DereferenceAllAccessibleTableScan.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genFTree(const FTree& tree, fw::FileWriter& out) {
   auto& rootNode = tree.getRootNode();
   FTreeTranslator trans(tree);
   out << fw::fmt("struct {} {{", trans.classname()) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   Graphviz(out).gen(rootNode) << "*/" << fw::verbosity(true) << fw::endl();
   FNodeListTypes(out, tree).gen(rootNode) << fw::endl()
                                           << fw::fmt("{} cl;", FTreeUtil(rootNode).listType()) << fw::endl()
                                           << fw::endl()
                                           << fw::fmt("// static constexpr std::string classname = \"{}\";", trans.classname()) << fw::endl();
   FNodeSize(out).gen(rootNode) << fw::endl();
   // Printer(out).gen(rootNode) << fw::endl();
   // FNodePrinterGraphviz(out).gen(rootNode) << fw::endl();
   FTreePushBack(out, tree).gen(rootNode);
   // FNodeStatistics(out).gen(rootNode) << fw::endl();
   if (tree.wasMerged() && (!tree.getTopIterator()->getIteratedIUs().empty() && !tree.getLowerIterator()->getIteratedIUs().empty())) {
      // if the right tree is composed, the iterators are empty and appendEmptyTree would likely generate not compiling code (in topmost pipeline)
      auto useHTV = getHTVModeSetting();

      HandleStorage(out, tree).gen(rootNode) << fw::endl();
      Reserve(out).gen(rootNode) << fw::endl();
      if (useHTV != HTVMode::NONE && tree.getTopTree()->isComposedTree()) {
         AppendEmptyTreeHTV(out, tree, true).gen(rootNode) << fw::endl();
         AppendEmptyTreeHTV(out, tree, false).gen(rootNode) << fw::endl();
      } else {
         AppendEmptyTree(out, tree, true).gen(rootNode) << fw::endl();
         AppendEmptyTree(out, tree, false).gen(rootNode) << fw::endl();
      }

      if (useHTV == HTVMode::LAZY && tree.getLowerTree()->isComposedTree()) {
         InsertAsChildHTVLazy(out, tree).gen(rootNode) << fw::endl();
      } else if (useHTV == HTVMode::HTV && tree.getLowerTree()->isComposedTree()) {
         InsertHandleStorage(out, tree).gen(rootNode) << fw::endl();
         InsertAsChildHTV(out, tree).gen(rootNode) << fw::endl();
      } else {
         InsertHandleStorage(out, tree).gen(rootNode) << fw::endl();
         InsertAsChild(out, tree, true).gen(rootNode) << fw::endl();
         InsertAsChild(out, tree, false).gen(rootNode) << fw::endl();
      }
   }

   std::unordered_set<size_t> generatedIterators;
   for (auto& iter : tree.getIterators()) {
      genIterator(iter, out, generatedIterators);
      out << fw::endl();
      if (!iter.hasReferencedIterator())
         out << fw::fmt("{0} begin{1}(size_t offset=0) {{ return {0}::begin(*this, offset); }}", FTreeUtil::getIteratorName(iter), iter.getIteratorID()) << fw::endl()
             // << fw::fmt("{0} end{1}() {{ return {0}::end(*this); }}", FTreeUtil::getIteratorName(iter), iter.getIteratorID()) << fw::endl()
             << fw::endl();
   }
   out << "};" << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
