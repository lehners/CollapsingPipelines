#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct Constructor : public FIteratorGenerator {
   FWContainer currentList = fw::nop();
   const FNode* parentNode = nullptr;
   const FNode* firstComposedNode = nullptr;
   bool isReferencedSubtree = false;
   bool copyConstructor = false;

   Constructor(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { genCode(node); }
   void visit(const FNodeMerged& node) override { genCode(node); }
   void visit(const FNodeReferencing& node) override { genCode(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { genCode(node); }

   void genCode(const FNode& node);

   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void Constructor::visitRoot(const FNodeMerged& node) {
   if (iterator.hasReferencedIterator())
      return;
   out << fw::pushSeparator(",", true, false)
       << fw::fmt("{}({}::Iterator&& handle, [[maybe_unused]] {}& fti)", FTreeUtil::getIteratorName(iterator), FTreeUtil(node).listType(), FTreeTranslator(iterator.getOwner()).classname()) << fw::endl()
       << fw::fmt(" : {}(std::move(handle))", FTreeUtil(node).iteratorVar()) << fw::endl();

   visit(node.getOwningNode());

   out << "{" << fw::endl()
       << "  assert(!isAnyLast());" << fw::endl()
       << "}" << fw::endl();

   out << fw::fmt("{0}(const {0}& other)", FTreeUtil::getIteratorName(iterator)) << fw::endl()
       << fw::fmt(" : {0}(other.{0})", FTreeUtil(node).iteratorVar());

   copyConstructor = true;
   visit(node.getOwningNode());

   out << " {" << fw::endl()
       << "  assert(!isAnyLast());" << fw::endl()
       << "}" << fw::endl()
       << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
inline void Constructor::genCode(const FNode& node) {
   auto useHTV = getHTVModeSetting();

   if (copyConstructor) {
      if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
         out << fw::separator() << fw::condition(copyConstructor, fw::fmt("{0}(other.{0})", FTreeUtil(node).iteratorVar()), fw::fmt("{}({}.begin())", FTreeUtil(node).iteratorVar(), currentList))
             << fw::separator() << fw::fmt("htvCopy{}(std::make_unique<{}>(std::get<1>(*{})))", node.getNodeId(), FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), FTreeUtil(node).iteratorVar())
             << fw::separator() << fw::fmt("htv_{0}(htvCopy{1}->relink{2}(other.htv_{0}))", FTreeUtil(node).iteratorVar(), node.getNodeId(), referenceID);
      } else if (useHTV == HTVMode::LAZY && firstComposedNode != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*firstComposedNode->getComposed(), node);
         out << fw::separator() << fw::fmt("htv_{0}(htvCopy{1}->relink{2}(other.htv_{0}))", FTreeUtil(node).iteratorVar(), firstComposedNode->getNodeId(), referenceID, FTreeUtil(*parentNode).iteratorVar());
      } else if (!currentList.isNOP()) {
         out << fw::separator() << fw::fmt("{0}(other.{0})", FTreeUtil(node).iteratorVar());
      }
   } else {
      if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
         out << fw::separator() << fw::condition(copyConstructor, fw::fmt("{0}(other.{0})", FTreeUtil(node).iteratorVar()), fw::fmt("{}({}.begin())", FTreeUtil(node).iteratorVar(), currentList))
             << fw::separator() << fw::fmt("htvCopy{}(std::make_unique<{}>(std::get<1>(*{})))", node.getNodeId(), FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), FTreeUtil(node).iteratorVar())
             << fw::separator() << fw::fmt("htv_{}(htvCopy{}->begin{}())", FTreeUtil(node).iteratorVar(), node.getNodeId(), referenceID);
      } else if (useHTV == HTVMode::LAZY && firstComposedNode != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*firstComposedNode->getComposed(), node);
         out << fw::separator() << fw::fmt("htv_{}({}::begin{}(htv_{}))", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*firstComposedNode->getComposed()), referenceID, FTreeUtil(*parentNode).iteratorVar());
      } else if (!currentList.isNOP()) {
         out << fw::separator() << fw::fmt("{}({})", FTreeUtil(node).iteratorVar(), FTreeUtil(node).beginFrom(parentNode, FWContainer(currentList)));
      }
   }

   // Evaluated while parentNode is still this node's own parent: below an index node iter<N> is an
   // Iterate<N> wrapping a chain cursor, so the stored element is one dereference further away than the
   // plain *iter<N> this used to build the child lists from.
   auto element = FTreeUtil(node).elementOf(parentNode, FTreeUtil(node).iteratorVar());
   TemporarySetter tsFC(firstComposedNode, node.getComposed() != nullptr ? &node : firstComposedNode);
   TemporarySetter tsRS(isReferencedSubtree, isReferencedSubtree || node.type == FNode::Reference);
   TemporarySetter tsPN(parentNode, &node);
   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         TemporarySetter ts(currentList, FTreeUtil(node).childList(iterator.getOwner(), *child, FWContainer(element)));
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
