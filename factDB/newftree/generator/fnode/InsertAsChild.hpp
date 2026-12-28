#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree//generator/util/FNodeGenerator.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct InsertAsChild : public FNodeGenerator {
   FTreeTranslator mergedFTreeTranslator;
   FTreeTranslator beforeTreeTranslator;
   FHandle parentHandle{"parentHandle", 0};
   IUSet currentIUsParent = {};
   const FNode* parentNode = nullptr;
   std::unordered_set<size_t> lostComposition;
   bool doCaching = false;

   InsertAsChild(FileWriter& o, const FTree& mergedFTree, bool caching)
      : FNodeGenerator(o),
        mergedFTreeTranslator(mergedFTree, "container"),
        beforeTreeTranslator(*mergedFTree.getLowerTree()),
        lostComposition(mergedFTree.collectLostCompositionNodes()),
        doCaching(caching) {}

   void visit(const FNodeOwning&) override { unreachable(); }
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeIndex& node) override;
   void visitRoot(const FNodeMerged& node) override;

   bool wasComposedBefore(const FNode& node) const;
};
// ---------------------------------------------------------------------------------------------------
// Since the handle is only owned by us and nobody can access it, it should be safe to use single-threaded containers.
inline void InsertAsChild::visitRoot(const FNodeMerged& node) {
   auto handleStorage = fw::condition(doCaching, ", [[maybe_unused]] InsertHandleStorage& hs");
   auto insertedHashtable = mergedFTreeTranslator.hasInsertIndexNode() ? FTreeUtil(*mergedFTreeTranslator.getFTree().getInsertedNode()).hashtableType() : fw::nop();
   auto insertIterator = fw::condition(mergedFTreeTranslator.hasInsertIndexNode(), fw::fmt("std::tuple<const {0}&, {0}::Entry*>", insertedHashtable), mergedFTreeTranslator.getLowerIteratorTranslator().getQualifiedIteratorName());
   out << fw::fmt("void insertAsChild({} {}, const {}& toInsert{}) {{", FTreeUtil(*mergedFTreeTranslator.getFTree().getLastMergedNode()).iteratorType(), parentHandle.gen(), insertIterator, handleStorage) << fw::endl()
       << fw::fmt("[[maybe_unused]] bool useCached{} = true;", node.getNodeId()) << fw::endl()
       << "auto& container = *this;" << fw::endl();
   TemporarySetter<const FNode*> tsParentNode(parentNode, mergedFTreeTranslator.getFTree().getLastMergedNode());
   apply(*mergedFTreeTranslator.getFTree().getInsertedNode());
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void InsertAsChild::visit(const FNodeMerged& node) {
   auto useHTV = getHTVModeSetting();

   FHandle newHandle("handle");
   auto collectedNodes = node.getCollectedNodes();
   IUSet currentIUs = currentIUsParent;
   for (auto& n : collectedNodes) {
      currentIUs.insert(n->getIUs().front());
   }

   auto createReferencedChildren = [&]() {
      bool hasNodeLostComposition = lostComposition.contains(node.getNodeId());
      if (useHTV == HTVMode::LAZY && hasNodeLostComposition && lostComposition.contains(parentNode->getNodeId()))
         out << fw::fmt("auto {} = toInsert.begin{}({});", FTreeUtil(node).iteratorVar(), node.getCollectedNodes().front()->getNodeId(), FTreeUtil(*parentNode).iteratorVar()) << fw::endl();
      else if (useHTV == HTVMode::LAZY && hasNodeLostComposition)
         out << fw::fmt("auto {} = toInsert.begin{}();", FTreeUtil(node).iteratorVar(), node.getCollectedNodes().front()->getNodeId()) << fw::endl();

      TemporarySetter<const FNode*> tsParentNode(parentNode, &node);
      TemporarySetter tsPH(parentHandle, newHandle);

      for (auto& child : node.getChildren()) {
         if (child->type != FNode::Reference)
            continue;
         assert(child->type == FNode::Reference);
         apply(*child);
      }
   };

   // collect the values
   for (auto& iu : node.getIUs()) {
      out << fw::fmt("auto& {} = toInsert.get<{}>();", iu, beforeTreeTranslator.iuEnum(*iu)) << fw::endl();
   }

   FNodeOwning* mergingNode = nullptr;
   for (auto& c : node.getChildren()) {
      if (c->type != FNode::Reference) {
         mergingNode = static_cast<FNodeOwning*>(c.get());
         break;
      }
   }
   if (mergingNode != nullptr || node.getMergedNode() != nullptr) { // has a required children
      out << fw::fmt("[[maybe_unused]] auto tuple{} = std::make_tuple({});", node.getNodeId(), fw::iter(currentIUs | std::views::transform([](const IU* iu) { return fw::lc("&", *iu); }), ", ")) << fw::endl();
      if (doCaching) {
         out << fw::fmt("bool useCached{0} = useCached{1} && hs.handle{0}map.contains(tuple{0});", node.getNodeId(), parentNode->getNodeId()) << fw::endl()
             << fw::fmt("if (!useCached{}) {{", node.getNodeId()) << fw::endl()
             << mergedFTreeTranslator.push_back(parentHandle, newHandle, node.getIUs()) << fw::endl()
             << fw::fmt("hs.handle{0}map[tuple{0}] = std::move({1});", node.getNodeId(), newHandle.gen()) << fw::endl();
      } else {
         out << mergedFTreeTranslator.push_back(parentHandle, newHandle, node.getIUs()) << fw::endl();
      }
      TemporarySetter tsCurrentIUs(currentIUsParent, currentIUs);
      createReferencedChildren();

      if (doCaching)
         out << fw::fmt("}}") << fw::endl()
             << fw::fmt("auto {0} = hs.handle{1}map[tuple{1}];", newHandle.gen(), node.getNodeId()) << fw::endl();

      TemporarySetter<const FNode*> tsParentNode(parentNode, &node);
      TemporarySetter tsPH(parentHandle, newHandle);
      for (auto& c : node.getChildren()) {
         if (c->type != FNode::Reference) {
            apply(*c);
         }
      }
   } else { // has only referenced children
      out << "[[maybe_unused]] " << mergedFTreeTranslator.push_back(parentHandle, newHandle, node.getIUs()) << fw::endl();
      createReferencedChildren();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void InsertAsChild::visit(const FNodeReferencing& node) {
   if (getHTVModeSetting() == HTVMode::LAZY && lostComposition.contains(node.getNodeId())) {
      out << fw::fmt("for (auto {0} = toInsert.begin{1}({2}); !{0}.isLast(); ++{0}) {{", FTreeUtil(node).iteratorVar(), node.getCollectedNodes().front()->getNodeId(), FTreeUtil(*parentNode).iteratorVar()) << fw::endl();
      for (auto& iu : node.getIUs()) {
         out << fw::fmt("auto& {} = {}.get<{}>();", iu, FTreeUtil(node).iteratorVar(), beforeTreeTranslator.iuEnum(*iu)) << fw::endl();
      }
      FHandle newHandle("handle");
      out << "[[maybe_unused]] " << mergedFTreeTranslator.push_back(parentHandle, newHandle, node.getIUs()) << fw::endl();
      TemporarySetter tsPH(parentHandle, newHandle);
      TemporarySetter<const FNode*> tsParentNode(parentNode, &node);

      for (auto& child : node.getChildren()) {
         apply(*child);
      }

      out << fw::fmt("}}") << fw::endl();

   } else {
      out << fw::fmt("std::get<{}>(*{}).merge(toInsert.get<{}>());", FTreeUtil(*parentNode).getChildIdx(node), parentHandle.gen(), beforeTreeTranslator.iuEnum(*node.getIUs().front())) << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void InsertAsChild::visit(const FNodeIndex& node) {
   auto childIdx = FTreeUtil(*parentNode).getChildIdx(node);
   out << fw::fmt("  std::get<{}>(*{}).emplace_back(std::get<0>(toInsert), std::get<1>(toInsert));", childIdx, parentHandle.gen()) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
