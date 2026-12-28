#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVConstruct : public FIteratorGenerator {
   const FNode* parent = nullptr;
   std::unordered_set<size_t> availableNodes;
   bool copyNotAvailable = false;

   HTVConstruct(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter), availableNodes(iterator.getOwner().collectComposedAvailableNodes(FTree::All)) {}

   void visitRoot(const FNodeMerged& node) override;

   void visit(const FNodeOwning& node) override { genIter(node); }
   void visit(const FNodeMerged& node) override { genIter(node); }
   void visit(const FNodeReferencing& node) override { genIter(node); }

   void genIter(const FNode& node) {
      assert(iterator.getRequiredNodeIDs().contains(node.getNodeId()));
      if (copyNotAvailable && !availableNodes.contains(node.getNodeId())) {
         out << fw::separator() << fw::fmt("{0}(other.{0})", FTreeUtil(node).iteratorVar());
      } else {
         out << fw::separator() << fw::fmt("{}(begin{}({}))", FTreeUtil(node).iteratorVar(), node.getNodeId(), FTreeUtil(*parent).iteratorVar());
      }
      TemporarySetter ts(parent, &node);
      recurseRequiredChildren(node);
   }
};
// ---------------------------------------------------------------------------------------------------
inline void HTVConstruct::visitRoot(const FNodeMerged& node) {
   auto& upperIter = *iterator.getOwner().getTopIterator();
   auto upperType = upperIter.getOwner().isComposedTree() ? FTreeUtil::getQualifiedHashtableViewName(upperIter) : FTreeUtil::getQualifiedIteratorName(upperIter);
   assert(iterator.getRequiredNodeIDs().contains(node.getNodeId()));

   auto initIterators = [&]() {
      out << fw::fmt("{}(begin{}())", FTreeUtil(node).iteratorVar(), node.getNodeId()) // the root node should always be available.
          << fw::pushSeparator(", ", false, false);
      TemporarySetter<const FNode*> ts(parent, &node);
      recurseRequiredChildren(node);
      out << fw::popSeparator()
          << " {}" << fw::endl();
   };

   out << fw::fmt("{}({}& u, HashtableType& h, HashtableType::Entry* l) : upper(u), ht(h), lower(l), lowerBegin(l), ", FTreeUtil::getHashtableViewName(iterator), upperType) << fw::endl();
   initIterators();
   copyNotAvailable = true;
   // a copy keeps the current chain position (appendEmptyTreeHTV takes the view by value and reads it
   // in place); only the remembered chain head travels along so a later restart still finds it.
   out << fw::fmt("{0}(const {0}& other) : upper(other.upper), ht(other.ht), lower(other.lower), lowerBegin(other.lowerBegin), ", FTreeUtil::getHashtableViewName(iterator)) << fw::endl();
   initIterators();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
