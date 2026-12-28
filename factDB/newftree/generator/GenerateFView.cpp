// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/fnode/Graphviz.hpp"
#include "factDB/newftree/generator/iterator/IteratorGraphviz.hpp"
#include "factDB/newftree/generator/view/ViewAdditionalIterators.hpp"
#include "factDB/newftree/generator/view/ViewConstructor.hpp"
#include "factDB/newftree/generator/view/ViewDereference.hpp"
#include "factDB/newftree/generator/view/ViewDereferenceReferences.hpp"
#include "factDB/newftree/generator/view/ViewGetIteratorRef.hpp"
#include "factDB/newftree/generator/view/ViewIncrement.hpp"
#include "factDB/newftree/generator/view/ViewIsLast.hpp"
#include "factDB/newftree/generator/view/ViewIterateNode.hpp"
#include "factDB/newftree/generator/view/ViewIteratedTupleSize.hpp"
#include "factDB/newftree/generator/view/ViewListReferences.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genView(const FTree& tree, fw::FileWriter& out) {
   auto& rootNode = tree.getRootNode();
   FTreeTranslator trans(tree);
   out << fw::fmt("struct {} {{", trans.classname()) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   Graphviz(out).gen(rootNode) << "*/" << fw::verbosity(true) << fw::endl();
   FTreePushBack(out, tree, false).gen(rootNode);
   ViewListReferences(out, tree).gen(rootNode);
   auto useHTV = getHTVModeSetting();
   for (auto& iter : tree.getIterators()) {
      if (useHTV == HTVMode::NONE) {
         genViewIterator(iter, out);
      } else {
         genHashtableView(iter, out);
      }
   }
   out << "};" << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genViewIterator(const factDB::FIterator& iter, fw::FileWriter& out) {
   out << fw::fmt("struct {} {{", FTreeUtil::getIteratorName(iter)) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   IteratorGraphviz(out, iter).gen() << "*/" << fw::verbosity(true) << fw::endl()
                                     << fw::fmt("const  {}& upper;", FTreeUtil::getQualifiedIteratorName(*iter.getOwner().getTopIterator())) << fw::endl()
                                     << fw::fmt("const  {}& lower;", FTreeUtil::getQualifiedIteratorName(*iter.getOwner().getLowerIterator())) << fw::endl();
   ViewAdditionalIterators(out, iter).gen() << fw::endl_non_empty();
   ViewConstructor(out, iter).gen() << fw::endl_non_empty();
   ViewIncrement(out, iter).gen();
   ViewIsLast(out, iter).gen()
      << fw::endl();
   ViewGetIteratorRef(out, iter).gen()
      << fw::endl();
   ViewIteratedTupleSize(out, iter).gen();
   ViewDereferenceReferences(out, iter).gen() << fw::endl();
   ViewDereference(out, iter).gen() << fw::endl();
   ViewIterateNode(out, iter).gen() << fw::endl()
                                    << fw::fmt("}};") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------