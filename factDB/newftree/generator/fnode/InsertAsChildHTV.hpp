#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree//generator/util/FNodeGenerator.hpp"
#include <ranges>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct InsertAsChildHTV : public FNodeGenerator {
   FTreeTranslator mergedFTreeTranslator;
   FTreeTranslator beforeTreeTranslator;
   FHandle parentHandle{"parentHandle", 0};
   const FNodeMerged* parentNode = nullptr;
   std::unordered_map<size_t, const FNode*> childNodeId2Parent;

   std::unordered_set<size_t> availableNodes;

   InsertAsChildHTV(FileWriter& o, const FTree& mergedFTree)
      : FNodeGenerator(o), mergedFTreeTranslator(mergedFTree, "container"), beforeTreeTranslator(*mergedFTree.getLowerTree()), availableNodes(mergedFTree.getLowerTree()->collectComposedAvailableNodes(FTree::IgnoreLowerRoots)) {
      for (auto iteratedNode : mergedFTree.getLowerIterator()->getRequiredNodeIDs())
         availableNodes.insert(iteratedNode);
   }

   void visit(const FNodeOwning&) override { unreachable(); }
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeMerged& node) override;
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
// Since the handle is only owned by us and nobody can access it, it should be safe to use single-threaded containers.
inline void InsertAsChildHTV::visitRoot(const FNodeMerged& node) {
   out << fw::fmt("void insertAsChildHTV({} {}, {} toInsert) {{", FTreeUtil(*mergedFTreeTranslator.getFTree().getLastMergedNode()).iteratorType(), parentHandle.gen(), mergedFTreeTranslator.getLowerIteratorTranslator().getQualifiedHashtableViewName()) << fw::endl()
       << fw::fmt("  [[maybe_unused]] bool useCached{} = false;", node.getNodeId()) << fw::endl()
       << fw::fmt("  auto& container = *this;") << fw::endl();
   TemporarySetter tsParentNode(parentNode, &node);
   apply(*mergedFTreeTranslator.getFTree().getInsertedNode());
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void InsertAsChildHTV::visit(const FNodeMerged& node) {
   FHandle newHandle("handle");
   auto collectedNodes = node.getCollectedNodes();
   for (const auto* n : collectedNodes) {
      for (auto& child : n->getChildren()) {
         childNodeId2Parent[child->getNodeId()] = n;
      }
   }

   size_t openendLoops = 0;
   for (auto* col : collectedNodes) {
      std::string prefix = "";
      if (!availableNodes.contains(col->getNodeId())) {
         // we have to iterate over a node since it is currently not available
         if (childNodeId2Parent.contains(col->getNodeId())) {
            auto& beforeParent = *childNodeId2Parent[col->getNodeId()];
            out << fw::fmt("for (auto {0} = toInsert.begin{1}({2}); !{0}.isLast(); ++{0}) {{", FTreeUtil(*col).iteratorVar(), col->getNodeId(), FTreeUtil(beforeParent).iteratorVar()) << fw::endl();
         } else {
            out << fw::fmt("for (auto {0} = toInsert.begin{1}(); !{0}.isLast(); ++{0}) {{", FTreeUtil(*col).iteratorVar(), col->getNodeId()) << fw::endl();
         }
         ++openendLoops;
      } else {
         out << fw::fmt("auto {0} = toInsert.get{0}();", FTreeUtil(*col).iteratorVar()) << fw::endl();
      }

      for (auto& iu : col->getIUs()) {
         out << fw::fmt("auto& {} = {}.get<{}>();", iu, FTreeUtil(*col).iteratorVar(), beforeTreeTranslator.iuEnum(*iu)) << fw::endl();
      }
   }

   // create this node
   out << "[[maybe_unused]]" << mergedFTreeTranslator.push_back(parentHandle, newHandle, node.getIUs()) << fw::endl();

   // create child nodes
   for (auto& child : node.getChildren()) {
      TemporarySetter tsParentHandle(parentHandle, newHandle);
      TemporarySetter tsParentNode(parentNode, &node);
      apply(*child);
   }
   for (size_t i = 0; i < openendLoops; ++i) {
      out << fw::fmt("}}") << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void InsertAsChildHTV::visit(const FNodeReferencing& node) {
   const FNode* iterNode = nullptr;
   for (auto& col : parentNode->getCollectedNodes()) {
      auto found = std::find_if(col->getChildren().begin(), col->getChildren().end(), [&node](auto& val) { return *val == node; });
      if (found != col->getChildren().end()) {
         iterNode = col;
         break;
      }
   }
   assert(iterNode != nullptr);
   out << fw::fmt("std::get<{}>(*{}).merge({}.get<{}>());", FTreeUtil(*parentNode).getChildIdx(node), parentHandle.gen(), FTreeUtil(*iterNode).iteratorVar(), beforeTreeTranslator.iuEnum(*node.getIUs().front())) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
