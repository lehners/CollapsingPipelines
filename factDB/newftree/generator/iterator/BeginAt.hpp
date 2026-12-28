#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
// Attention with operator++: BeginAt(5) may be different to 5 increments, since the increment does
// not check, if subtrees are empty. To be sure to increment properly, check if the subtree is empty.
// ---------------------------------------------------------------------------------------------------
struct BeginAt : public FIteratorGenerator {
   FWContainer currentList = "t.cl";
   FWContainer previousOffset = 0;
   FWContainer previousTotalSize = fw::nop();
   FWContainer initialShift;
   const FIterator* composedIterator = nullptr;
   const FNode* parentNode = nullptr;

   std::vector<std::tuple<std::reference_wrapper<FNode>, size_t, std::reference_wrapper<FNode>>> previousIterators;
   BeginAt(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { visitAll(node); }
   void visit(const FNodeReferencing& node) override { visitAll(node); }
   void visit(const FNodeMerged& node) override { visitAll(node); }
   // keep the index node: only it knows that its children hang below the iterator in the chain entry
   void visit(const FNodeIndex& node) override { visitAll(node); }
   void visitAll(const FNode& node);
   void visitRoot(const FNodeMerged& node) override;

   private:
   void collectNodesIncrementOrder(std::stack<std::tuple<const FNode&, const FNode&>>& todos, const FNode& parent);
};
// ---------------------------------------------------------------------------------------------------
inline void BeginAt::visitRoot(const FNodeMerged& node) {
   if (iterator.hasReferencedIterator())
      return; // currently not for reference iterators

   out << fw::fmt("static {} beginAt({}& t, size_t idx, const std::vector<size_t>& bounds) {{", FTreeUtil::getIteratorName(iterator), FTreeTranslator(iterator.getOwner()).classname()) << fw::endl()
       << fw::fmt("  auto lowerBound = std::lower_bound(bounds.begin(), bounds.end(), idx);") << fw::endl()
       << fw::fmt("  assert(lowerBound != bounds.end());") << fw::endl()
       << fw::fmt("  auto idxOffset = (lowerBound - bounds.begin()) * 50;") << fw::endl()
       << fw::fmt("  {} i;", FTreeUtil::getIteratorName(iterator)) << fw::endl();

   previousOffset = "(idxOffset == 0 ? 0 : *(lowerBound-1))";
   initialShift = "idxOffset";

   visit(node);
   // get iterator at position i -> i.e. before is smaller and after offset is larger or equal

   out << "  return i;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void BeginAt::collectNodesIncrementOrder(std::stack<std::tuple<const FNode&, const FNode&>>& todos, const FNode& parent) {
   for (auto& child : parent.getChildren()) {
      if (isNodeRequired(*child)) {
         auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, *child);
         out << fw::fmt("i.htv_{} = {}::begin{}(i.htv_{});", FTreeUtil(*child).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedIterator), referenceID, FTreeUtil(parent).iteratorVar()) << fw::endl();
         todos.emplace(parent, *child);
         collectNodesIncrementOrder(todos, *child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void BeginAt::visitAll(const FNode& node) {
   auto useHTV = getHTVModeSetting();
   // ensure that ordering of the nodes considered here is equivalent to the increment.
   out << fw::fmt("size_t offset{} = {}", node.getNodeId(), previousOffset);

   out << fw::sendl()
       << "{" << fw::endl();
   if (useHTV == HTVMode::LAZY && composedIterator != nullptr) {
      std::stack<std::tuple<const FNode&, const FNode&>> todos;
      {
         auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, node);
         // same as in collectNodesIncrement, but the root node of the subtree is not yet covered
         out << fw::fmt("i.htv_{} = {}::begin{}(i.htv_{});", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedIterator), referenceID, FTreeUtil(*parentNode).iteratorVar()) << fw::endl();

         todos.emplace(*parentNode, node);
         collectNodesIncrementOrder(todos, node);
         out << fw::fmt("auto miniInc = [&](){{") << fw::endl();
      }

      size_t closing_brackets = 0;
      std::vector<FWContainer> initIterator;
      while (!todos.empty()) {
         auto [parent, child] = todos.top();
         todos.pop();
         FTreeUtil childUtil(child);
         out << fw::fmt("if (!i.htv_{0}.isLast()) {{ ++i.htv_{0}; }}", childUtil.iteratorVar()) << fw::endl()
             << fw::fmt("while (i.htv_{}.isLast()) {{", childUtil.iteratorVar()) << fw::endl();
         ++closing_brackets;

         auto referenceID = FTreeUtil::getComposedNodeId(*composedIterator, child);
         auto fmtString = fw::fmt("i.htv_{} = {}::begin{}(i.htv_{});", FTreeUtil(child).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedIterator), referenceID, FTreeUtil(parent).iteratorVar());
         initIterator.emplace_back(std::move(fmtString));
      }
      out << "  assert(false);" << fw::endl()
          << "  return;" << fw::endl()
          << "}" << fw::endl();
      for (auto iter = ++initIterator.rbegin(); iter != initIterator.rend(); ++iter) { // skip first entry
         out << *iter << fw::endl()
             << "}" << fw::endl();
      }
      out << "};" << fw::endl();
   } else {
      if (!previousTotalSize.isNOP()) {
         assert(parentNode != nullptr);
         if (parentNode->getChildren().size() == 1)
            ; // nothing has to be done, since we handle this case already below with node.getChildren().size() == 1 (single child => parent dictates sizeScaler)
         else if (node.isLeaf())
            out << fw::fmt("{} /= {}.size();", previousTotalSize, currentList) << fw::endl();
         else
            out << fw::fmt("size_t listSize{} = 0;", node.getNodeId()) << fw::endl()
                << fw::fmt("for (auto iter = {}.begin(); !iter.isLast(); ++iter) {{", currentList) << fw::endl()
                << fw::fmt("  listSize{} += std::get<{}>(*iter);", node.getNodeId(), FTreeUtil::getSizeIdx()) << fw::endl()
                << "}" << fw::endl()
                << fw::fmt("{} /= listSize{};", previousTotalSize, node.getNodeId()) << fw::endl();

         out << fw::endl();
      }
   }

   // here we use the node, at which we are currently since we iterate already over the parent. This leads to problems if the node has no size field as within HTV
   // => we probably have to fix this in the HTV such that this scaler is not used if we destroyed a composed tree.
   bool htvComposed = useHTV == HTVMode::LAZY && composedIterator != nullptr;
   auto tupleSize = fw::condition(node.isLeaf() || htvComposed, 1, fw::fmt("std::get<{}>({})", FTreeUtil::getSizeIdx(), FTreeUtil(node).elementOf(parentNode, fw::fmt("i.{}", FTreeUtil(node).iteratorVar()))));
   auto sizeScaler = fw::condition(previousTotalSize.isNOP() || htvComposed, 1, FWContainer(previousTotalSize));

   out << fw::condition(!htvComposed, fw::fmt("i.{} = {};", FTreeUtil(node).iteratorVar(), FTreeUtil(node).beginFrom(parentNode, FWContainer(currentList)))) << fw::endl()
       << fw::condition(!initialShift.isNOP(), fw::fmt("i.{} += {};", FTreeUtil(node).iteratorVar(), initialShift)) << fw::endl_non_empty()
       << fw::fmt("const size_t sizeScaler{} = {};", node.getNodeId(), sizeScaler) << fw::endl()
       << fw::fmt("while (offset{0} + sizeScaler{0} * {1} <= idx) {{", node.getNodeId(), tupleSize) << fw::endl()
       << fw::fmt("  offset{0} += sizeScaler{0} * {1};", node.getNodeId(), tupleSize) << fw::endl()
       << fw::condition(htvComposed, "miniInc();", fw::fmt("++i.{};", FTreeUtil(node).iteratorVar())) << fw::endl()
       << fw::fmt("  assert(!i.isLast());") << fw::endl()
       << fw::fmt("}}") << fw::endl()
       << "}" << fw::endl();
   if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
      auto referenceID = FTreeUtil::getComposedNodeId(*node.getComposed(), node);
      out << fw::fmt("i.htvCopy{} = std::make_unique<{}>(std::get<1>(*i.{}));", node.getNodeId(), FTreeUtil::getQualifiedHashtableViewName(*node.getComposed()), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("i.htv_{} = i.htvCopy{}->begin{}();", FTreeUtil(node).iteratorVar(), node.getNodeId(), referenceID) << fw::endl();
   }
   if (node.getChildren().size() == 1) {
      out << fw::fmt("[[maybe_unused]] size_t tupleSize{} = {};", node.getNodeId(), sizeScaler) << fw::endl();
   } else if (composedIterator == nullptr) {
      out << fw::fmt("[[maybe_unused]] size_t tupleSize{} = std::get<{}>({}) * {};", node.getNodeId(), FTreeUtil::getSizeIdx(), FTreeUtil(node).elementOf(parentNode, fw::fmt("i.{}", FTreeUtil(node).iteratorVar())), sizeScaler) << fw::endl();
   }

   initialShift = fw::nop();

   previousOffset = fw::fmt("offset{}", node.getNodeId());
   // Computed before parentNode is retargeted below: it is this node's own parent that decides whether
   // i.iter<N> is a bare list cursor or an Iterate<N> around a chain cursor, and hence how far it has to be
   // dereferenced to reach the stored element. The tupleSize expressions above already use elementOf.
   auto element = FTreeUtil(node).elementOf(parentNode, fw::fmt("i.{}", FTreeUtil(node).iteratorVar()));
   TemporarySetter tsCI(composedIterator, node.getComposed() != nullptr ? node.getComposed() : composedIterator);
   if (!htvComposed) {
      for (auto& child : node.getChildren()) {
         if (isNodeRequired(*child)) {
            TemporarySetter tParentNode(parentNode, &node);
            TemporarySetter tCurrentList(currentList, FTreeUtil(node).childList(iterator.getOwner(), *child, FWContainer(element)));
            TemporarySetter tPreviousTotalSize(previousTotalSize, fw::fmt("tupleSize{}", node.getNodeId()));
            apply(*child);
         }
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
