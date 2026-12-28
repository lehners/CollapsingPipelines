// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/hashtableview/HTVConstruct.hpp"
#include "factDB/newftree/generator/hashtableview/HTVDereference.hpp"
#include "factDB/newftree/generator/hashtableview/HTVGet.hpp"
#include "factDB/newftree/generator/hashtableview/HTVGetIteratorRef.hpp"
#include "factDB/newftree/generator/hashtableview/HTVIncrement.hpp"
#include "factDB/newftree/generator/hashtableview/HTVIsLast.hpp"
#include "factDB/newftree/generator/hashtableview/HTVIterateNode.hpp"
#include "factDB/newftree/generator/hashtableview/HTVIteratorVariables.hpp"
#include "factDB/newftree/generator/iterator/IteratorGraphviz.hpp"
#include "hashtableview/HTVIteratedTupleSize.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genHashtableView(const factDB::FIterator& iter, fw::FileWriter& out) {
   FWContainer htValueType;
   auto& iterToUse = *iter.getOwner().getLowerIterator();
   auto genTypeTuple = algebra::HashTableTranslator::genTypeTuple(iterToUse.getIteratedIUs());
   FWContainer valueType = FTreeUtil::getQualifiedIteratorName(iterToUse);
   if (SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get())
      valueType = fw::lc(fw::lc("std::tuple<size_t, ", std::move(valueType), ">"));
   algebra::HashTableTranslator htTranslator("hashtable", std::move(genTypeTuple), valueType);

   auto& upperIter = *iter.getOwner().getTopIterator();
   auto upperType = upperIter.getOwner().isComposedTree() ? FTreeUtil::getQualifiedHashtableViewName(upperIter) : FTreeUtil::getQualifiedIteratorName(upperIter);
   out << fw::fmt("struct {} {{", FTreeUtil::getHashtableViewName(iter)) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl()
       << IteratorGraphviz(out, iter) << "*/" << fw::verbosity(true) << fw::endl()
       << fw::fmt("  using HashtableType = {};", htTranslator.classname()) << fw::endl()
       << fw::fmt("  {} upper;", upperType) << fw::endl()
       << fw::fmt("  HashtableType& ht;") << fw::endl()
       << fw::fmt("  {} lower;", htTranslator.lookupType()) << fw::endl()
       // the head of the chain `lower` walks. `lower` is the cursor and is destroyed by iteration,
       // so a sibling node that has to restart the chain (see HTVIncrement) needs the head kept around.
       << fw::fmt("  {} lowerBegin;", htTranslator.lookupType()) << fw::endl();
   HTVIterateNode(out, iter).gen() << fw::endl();
   HTVIteratorVariables(out, iter).gen();
   HTVGetIteratorRef(out, iter).gen();
   HTVIsLast(out, iter).gen();
   HTVGet(out, iter).gen();
   HTVDereference(out, iter).gen();
   HTVIteratedTupleSize(out, iter).gen();
   HTVIncrement(out, iter).gen();
   HTVConstruct(out, iter).gen()
      // HTVGet(out, iter).gen();
      // ViewDereference(out, iter).gen()
      << fw::fmt("}};") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------