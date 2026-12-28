#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/ranges.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct Increment : public FIteratorGenerator {
   std::unordered_set<size_t> fixedNodes;
   std::unordered_set<size_t> variableNodes;
   std::unordered_set<size_t> containedNodes;
   std::unordered_set<size_t> composedNodes;

   const FIterator* composedIterator = nullptr;

   struct QueueHelper {
      const FNode* parent;
      const FNode* child;
      const FIterator* composed_iterator;
      // needed to reach the parent's element: if the grandparent is index-backed, iter<parent> is an
      // Iterate<parent> wrapping a chain cursor and the element sits one dereference further in
      const FNode* grandParent;
   };
   std::stack<QueueHelper> todos;
   const FNode* parentNode = nullptr;

   Increment(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {}

   void visit(const FNodeOwning& node) override { visitAll(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { visitAll(node); }
   void visitAll(const FNode& node);
   void visitRoot(const FNodeMerged& node) override;

   void generateCode();
};
// ---------------------------------------------------------------------------------------------------
inline void Increment::visitRoot(const FNodeMerged& node) {
   containedNodes = inIteratorContainedIDs();
   if (iterator.hasReferencedIterator()) {
      fixedNodes = iterator.getReferencedIterator().getTransitiveRequiredNodeIDs();
      if (fixedNodes.empty()) // handle case where only root node is fixed
         fixedNodes.insert(iterator.getOwner().getRootNode().getNodeId());
   }
   for (auto& nodeId : iterator.getRequiredNodeIDs()) {
      if (!fixedNodes.contains(nodeId)) {
         assert(containedNodes.contains(nodeId));
         variableNodes.insert(nodeId);
      }
   }

   out << fw::fmt("{}& operator++() {{ size_t v = 0; return increment(v); }}", FTreeUtil::getIteratorName(iterator)) << fw::endl()
       << fw::fmt("{}& increment([[maybe_unused]] size_t& rootIncs) {{", FTreeUtil::getIteratorName(iterator)) << fw::endl();

   if (variableNodes.empty()) {
      for (const auto& f : containedNodes) {
         out << fw::fmt("iter{}.setEnd();", f) << fw::endl();
      }
      out << "assert(isLast());" << fw::endl();
   } else {
      if (variableNodes.contains(iterator.getOwner().getRootNode().getNodeId()))
         todos.emplace(nullptr, &iterator.getOwner().getRootNode(), node.getComposed(), nullptr);
      visit(node.getOwningNode());
      generateCode();
   }
   out << "return *this;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void Increment::generateCode() {
   auto useHTV = getHTVModeSetting();
   if (todos.empty())
      return;
   auto cur = todos.top();
   todos.pop();

   FTreeUtil childUtil(*cur.child);

   auto rootInc = cur.parent == nullptr ? "++rootIncs;" : "";
   if (useHTV == HTVMode::LAZY && composedNodes.contains(cur.child->getNodeId())) {
      out << fw::fmt("if (!htv_{0}.isLast()) {{ ++htv_{0}; {1} }}", childUtil.iteratorVar(), rootInc) << fw::endl()
          << fw::fmt("while (htv_{}.isLast()) {{", childUtil.iteratorVar()) << fw::endl();
   } else if (useHTV == HTVMode::LAZY && cur.child->getComposed() != nullptr) {
      auto referenceID = FTreeUtil::getComposedNodeId(*cur.child->getComposed(), *cur.child);

      out << fw::fmt("if (!{0}.isLast()) {{ ++{0}; htv_{0} = std::get<1>(*{}).begin{1}(); {2} }}", childUtil.iteratorVar(), referenceID, rootInc) << fw::endl()
          << fw::fmt("while ({}.isLast()) {{", childUtil.iteratorVar()) << fw::endl();
   } else {
      out << fw::fmt("if (!{0}.isLast()) {{ ++{0}; {1} }}", childUtil.iteratorVar(), rootInc) << fw::endl()
          << fw::fmt("while ({}.isLast()) {{", childUtil.iteratorVar()) << fw::endl();
   }

   auto isTodoEmpty = todos.empty();
   // do recursive call here
   generateCode();

   if (isTodoEmpty) {
      for (const auto& f : containedNodes) {
         if (useHTV == HTVMode::LAZY && composedNodes.contains(f)) {
            out << fw::fmt("htv_iter{}.setEnd();", f) << fw::endl();
         } else {
            out << fw::fmt("iter{}.setEnd();", f) << fw::endl();
         }
      }
      out << "assert(isLast());" << fw::endl()
          << "return *this;" << fw::endl();
      // do not increment this node since it is the root node
   } else {
      assert(cur.parent != nullptr);
      // todo: where do we get the value from?
      if (useHTV == HTVMode::LAZY && cur.composed_iterator != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*cur.composed_iterator, *cur.child);
         out << fw::fmt("htv_{} = {}::begin{}(htv_{});", childUtil.iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*cur.composed_iterator), referenceID, FTreeUtil(*cur.parent).iteratorVar()) << fw::endl();
      } else if (useHTV == HTVMode::LAZY && cur.child->getComposed() != nullptr) {
         auto referenceID = FTreeUtil::getComposedNodeId(*cur.child->getComposed(), *cur.child);
         out << fw::fmt("{} = {};", childUtil.iteratorVar(), FTreeUtil(*cur.parent).childCursor(iterator.getOwner(), *cur.child, FTreeUtil(*cur.parent).elementOf(cur.grandParent, FTreeUtil(*cur.parent).iteratorVar()))) << fw::endl()
             << fw::fmt("if (!{}.isLast()) {{", childUtil.iteratorVar()) << fw::endl()
             << fw::fmt("  htvCopy{} = std::make_unique<{}>(std::get<1>(*{}));", cur.child->getNodeId(), FTreeUtil::getQualifiedHashtableViewName(*cur.child->getComposed()), childUtil.iteratorVar()) << fw::endl()
             << fw::fmt("  htv_{} = htvCopy{}->begin{}();", childUtil.iteratorVar(), cur.child->getNodeId(), referenceID) << fw::endl()
             << fw::fmt("}}") << fw::endl();
      } else {
         out << fw::fmt("{} = {};", childUtil.iteratorVar(), FTreeUtil(*cur.parent).childCursor(iterator.getOwner(), *cur.child, FTreeUtil(*cur.parent).elementOf(cur.grandParent, FTreeUtil(*cur.parent).iteratorVar()))) << fw::endl();
      }
   }
   out << "}" << fw::endl();

   if (useHTV == HTVMode::LAZY && (cur.composed_iterator != nullptr || cur.child->getComposed() != nullptr)) {
      out << fw::fmt("// assert(!htv_{}.isLast());", childUtil.iteratorVar()) << fw::endl();
   } else {
      out << fw::fmt("assert(!{}.isLast());", childUtil.iteratorVar()) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void Increment::visitAll(const FNode& node) {
   // generate stack of necessary nodes for increment in inverse order
   const FNode* grandParent = parentNode; // parent of `node`, i.e. the grandparent of the children below
   TemporarySetter tsPN(parentNode, &node);
   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) { // for some reason we must not remove this line since the code will break otherwise for query epinions_cyclic_q9_37
         // maybe because variable nodes does not contain fixed nodes...
         TemporarySetter tsCI(composedIterator, node.getComposed() != nullptr ? node.getComposed() : composedIterator);
         if (variableNodes.contains(child->getNodeId())) {
            todos.emplace(&node, child.get(), composedIterator, grandParent);
            if (composedIterator != nullptr)
               composedNodes.insert(child->getNodeId());
         }
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
