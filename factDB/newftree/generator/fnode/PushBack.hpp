#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct FTreePushBack : public FNodeGenerator {
   private:
   FWContainer currentList = fw::lc("cl");
   FWContainer parentHandleType = fw::nop();
   bool genPushBacks = true;
   bool isReferencedTree = false;
   bool isComposedTree = false;
   bool hasLostComposition = false;
   const FTree& tree;
   std::unordered_set<size_t> lostComposition;
   const std::unordered_set<size_t> upperTreeNodes;
   std::unordered_set<size_t> availableNodesLazy;
   std::unordered_set<size_t> availableNodesLazyUpper;

   public:
   FTreePushBack(FileWriter& o, const FTree& tree_, bool genPushBacks_ = true)
      : FNodeGenerator(o),
        genPushBacks(genPushBacks_),
        tree(tree_),
        lostComposition(tree.collectLostCompositionNodes()),
        upperTreeNodes(tree.collectUpperTreeNodes()),
        availableNodesLazy(tree.collectComposedAvailableNodes(FTree::LazyNodes)),
        availableNodesLazyUpper(tree.wasMerged() ? tree.getTopTree()->collectComposedAvailableNodes(FTree::LazyNodes) : std::unordered_set<size_t>{}) {}
   void visit(const FNodeOwning& node) override;
   void visit(const FNodeReferencing& node) override;
   void visit(const FNodeMerged& node) override;
   void visit(const FNodeIndex& node) override;
   virtual void visitRoot(const FNodeMerged& node);

   void genPushbackEnum(const FNode& node) const;
   void genBody(const FNode& node);

   static FWContainer getPushbackEnum(const FNode& node) { return fw::fmt("PBEnum{}", node.getNodeId()); }
   static FWContainer getPushbackEnumValue(const FNode& node, const IU& iu) { return fw::fmt("PBEnum{}::{}", node.getNodeId(), iu); }
};
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::visitRoot(const FNodeMerged& node) {
   visit(node);
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::visit(const FNodeMerged& node) {
   genPushbackEnum(node);
   genBody(node);
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::visit(const FNodeIndex& node) {
   TemporarySetter tshLC(hasLostComposition, true);
   genPushbackEnum(node);
   // generate for all children
   for (const auto& child : node.getChildren()) {
      TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), "parentHandle"));
      TemporarySetter tsParentHandleType(parentHandleType, FTreeUtil(node).elementType());
      TemporarySetter tsGenPushBack(genPushBacks, false);
      TemporarySetter tsisReferencedTree(isReferencedTree, true);
      apply(*child);
   }
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::visit(const FNodeReferencing& node) {
   FWContainer pushbackEnum = getPushbackEnum(node);
   FWContainer handleParameter = fw::condition(!parentHandleType.isNOP(), fw::fmt("{}& parentHandle, ", parentHandleType));

   genPushbackEnum(node);
   if (getHTVModeSetting() == HTVMode::LAZY) {
      // TemporarySetter tsGenPushBack(genPushBacks, false);
      TemporarySetter tsisReferencedTree(isReferencedTree, true);
      genBody(node);
   } else {
      // generate for all children
      for (const auto& child : node.getChildren()) {
         TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), "parentHandle"));
         TemporarySetter tsParentHandleType(parentHandleType, FTreeUtil(node).elementType());
         TemporarySetter tsGenPushBack(genPushBacks, false);
         TemporarySetter tsisReferencedTree(isReferencedTree, true);
         apply(*child);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::visit(const FNodeOwning& node) {
   genPushbackEnum(node);
   genBody(node);
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::genBody(const FNode& node) {
   // if we see a composed node, we cannot generate the push_backs since we only store the HTV
   TemporarySetter tshLC(hasLostComposition,
                         (hasLostComposition && tree.getInsertedNode()->getNodeId() != node.getNodeId()) ||
                            (node.type == FNode::Reference && (availableNodesLazyUpper.contains(node.getCollectedNodes().front()->getNodeId()) || availableNodesLazy.contains(node.getNodeId()) || lostComposition.contains(node.getNodeId()))));

   TemporarySetter tsCS(isComposedTree, isComposedTree || node.getComposed() != nullptr);
   TemporarySetter tsGenPushBack(genPushBacks, genPushBacks && (getHTVModeSetting() != HTVMode::LAZY || (!isReferencedTree && !isComposedTree) || (isReferencedTree && hasLostComposition)));
   FWContainer pushbackEnum = getPushbackEnum(node);
   FWContainer handleParameter = fw::condition(!parentHandleType.isNOP(), fw::fmt("{}& parentHandle, ", parentHandleType));
   auto doTlsLists = factDB::SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();
   auto listType = SettingBase::getSetting<factDB::infra::list::ListTypeEnum>("codegen.factorized.listType")->get();
   if (genPushBacks) {
      if (doTlsLists && parentHandleType.isNOP()) { // root + thread_local list push_back
         out << fw::fmt("{}::reference local() {{ return cl.local(); }}", FTreeUtil(node).listType()) << fw::endl()
             << fw::fmt("{0}::Iterator push_back({1}, {2}, {0}::reference local) {{", FTreeUtil(node).listType(), pushbackEnum, FTreeUtil(node).genParamList()) << fw::endl();
         if (listType == infra::list::TLFastDequeList || listType == infra::list::TbbTLFastDequeList || listType == infra::list::FastDequeEnum || listType == infra::list::FastDequeEnumInlining) {
            out << fw::fmt("{}::Iterator handle = cl.emplace_back(local);", FTreeUtil(node).listType()) << fw::endl();
         } else {
            out << fw::fmt("local.emplace_back();") << fw::endl()
                << fw::fmt("{}::Iterator handle(cl.list.begin(), local.end() - 1);", FTreeUtil(node).listType(), currentList) << fw::endl();
         }
      } else {
         const bool locked = infra::list::hasLock(listType) && node.needsLock();
         out << fw::fmt("{}::Iterator push_back({}{}, {}) {{", FTreeUtil(node).listType(), handleParameter, pushbackEnum, FTreeUtil(node).genParamList()) << fw::endl()
             << fw::condition(locked, fw::fmt("auto locked = std::lock_guard({});", currentList)) << fw::endl_non_empty()
             << fw::fmt("auto handle = {}.{}();", currentList, locked ? "lockedEmplaceBack" : "emplace_back") << fw::endl();
      }

      for (const IU* iu : node.getIUs()) {
         out << fw::fmt("{} = {};", fw::get(FTreeUtil(node).getIUIdx(*iu), "*handle"), iu) << fw::endl();
      }
      out << "  return handle;" << fw::endl()
          << "}" << fw::endl()
          << fw::endl();
   } else if (!isReferencedTree) {
      out << fw::fmt("// pushback not generated for children of reference node ({}) or HTV", pushbackEnum) << fw::endl()
          << fw::endl();
   }

   // generate for all children
   for (const auto& child : node.getChildren()) {
      TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), "parentHandle"));
      TemporarySetter tsParentHandleType(parentHandleType, FTreeUtil(node).elementType());
      apply(*child);
   }
}
// ---------------------------------------------------------------------------------------------------
inline void FTreePushBack::genPushbackEnum(const FNode& node) const {
   FWContainer pushbackEnum = getPushbackEnum(node);
   auto collectedNodes = node.getCollectedNodes();
   if (collectedNodes.size() == 1) {
      auto& otherNode = isReferencedTree ? node : *collectedNodes.front();
      auto& topTree = *tree.getTopTree();
      auto& usedTree = topTree.containsNode(otherNode) ? topTree : *tree.getLowerTree();
      out << fw::fmt("using {} = {}::{};", pushbackEnum, FTreeTranslator(usedTree).classname(), getPushbackEnum(otherNode)) << fw::endl()
          << fw::fmt("using enum {}::{};", FTreeTranslator(usedTree).classname(), getPushbackEnum(otherNode)) << fw::endl();
   } else {
      out << fw::pushSeparator(", ")
          << fw::fmt("enum {} {{ {} }};", pushbackEnum, fw::iter(node.getIUs())) << fw::endl()
          << fw::endl() << fw::popSeparator();
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
