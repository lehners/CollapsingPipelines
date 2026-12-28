#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include "factDB/util/TemporaySetter.hpp"
#include <optional>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct IteratedTupleSize : public FIteratorGenerator {
   private:
   FWContainer previousSizeVar = "unspecified";

   protected:
   using TemporarySetterVector = std::vector<std::unique_ptr<TemporarySetterBase>>;

   FWContainer currentList = "unspecified";
   FWContainer loopIterator = "unspecified";
   const FIterator* composedSubtree = nullptr;
   const FNode* parent = nullptr;
   std::unordered_set<size_t> availableNodes;

   public:
   IteratedTupleSize(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter), availableNodes(iter.getOwner().collectComposedAvailableNodes(FTree::LazyNodes)) {};

   void visitRoot(const FNodeMerged& node) override;
   void visit(const FNodeOwning& node) override { visitAll(node); }
   void visit(const FNodeReferencing& node) override { visitAll(node); }
   void visit(const FNodeIndex& node) override { visitAll(node); }
   void visit(const FNodeMerged& node) override { visitAll(node); }
   void visitAll(const FNode& node);

   TemporarySetterVector start_cache_code(const FNode& node);
   void end_cache_code(const FNode& node, TemporarySetterVector& tmpSetter);
};
// ---------------------------------------------------------------------------------------------------
inline void IteratedTupleSize::visitRoot(const FNodeMerged& node) {
   FWContainer vSize = fw::fmt("size{}", node.getNodeId());
   FWContainer vSum = fw::fmt("totalSize");
   out << "size_t iteratedTupleSize([[maybe_unused]] bool useCache=true) const {" << fw::endl();

   bool iterateFirst = (iterator.hasReferencedIterator() && !isNodeRequiredByReferenceIterator(node) && !isNodeRequired(node)) || iterator.getRequiredNodeIDs().empty();
   if (!iterateFirst) { // root is fixed = required case
      out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
          << fw::fmt("size_t {} = 1;", vSize) << fw::endl();
      TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);

      auto curLastVarTmp = start_cache_code(node);
      for (auto& child : node.getChildren()) {
         TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar().dereference()));
         apply(*child);
      }
      end_cache_code(node, curLastVarTmp);
      out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl();
   } else {
      TemporarySetter tsIter(loopIterator, fw::fmt("iterSize{}", node.getNodeId()));
      out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
          << fw::fmt("for (auto iterSize{0} = {1}; !iterSize{0}.isLast(); ++iterSize{0}) {{", node.getNodeId(), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("  size_t {} = 1;", vSize) << fw::endl();
      TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);

      auto curLastVarTmp = start_cache_code(node);
      for (auto& child : node.getChildren()) {
         // need to dereference due to other loop
         TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), const_cast<const FWContainer&>(loopIterator).dereference()));
         apply(*child);
      }
      end_cache_code(node, curLastVarTmp);
      out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl()
          << fw::fmt("}}") << fw::endl();
   }

   out << "  return totalSize;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline IteratedTupleSize::TemporarySetterVector IteratedTupleSize::start_cache_code(const FNode& node) {
   bool doCacheSetting = SettingBase::getSetting<bool>("codegen.cacheCountStar")->get();
   bool doCache = doCacheSetting && isNodeInIteratorContained(node) && hasNotRequiredChild(node) && !hasRequiredChild(node) && (getHTVModeSetting() != HTVMode::LAZY || node.getComposed() == composedSubtree);
   auto currentSizeVar = fw::fmt("size{}PL", node.getNodeId());
   TemporarySetterVector vec;
   if (doCache) {
      // leaf of the current iterator => cache the result for speedup in other steps
      out << fw::fmt("if (useCache && std::get<{}>(*{}) != 0) {{", FTreeUtil::getSizeIdx(), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("  {} *= std::get<{}>(*{});", previousSizeVar, FTreeUtil::getSizeIdx(), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("}} else {{") << fw::endl()
          << fw::fmt("  size_t {} = 1;", currentSizeVar) << fw::endl();
      vec.push_back(TemporarySetterBase::create(previousSizeVar, std::move(currentSizeVar)));
   }
   return vec;
}
// ---------------------------------------------------------------------------------------------------
inline void IteratedTupleSize::end_cache_code(const FNode& node, TemporarySetterVector& tmpSetter) {
   if (!tmpSetter.empty()) { // now cache the result, maybe we can use it later
      tmpSetter.clear(); // undo the temporary setting
      auto currentSizeVar = fw::fmt("size{}PL", node.getNodeId());
      out << fw::fmt("if (useCache) std::get<{}>(*{}) = {};", FTreeUtil::getSizeIdx(), FTreeUtil(node).iteratorVar(), currentSizeVar) << fw::endl()
          << fw::fmt("{} *= {};", previousSizeVar, currentSizeVar) << fw::endl()
          << "}" << fw::endl();
   }
}
// ---------------------------------------------------------------------------------------------------
inline void IteratedTupleSize::visitAll(const FNode& node) {
   auto useHTV = getHTVModeSetting();
   FWContainer vSize = fw::fmt("size{}", node.getNodeId());
   FWContainer vSum = fw::fmt("sum{}", node.getNodeId());

   auto doCache = start_cache_code(node);
   if (isNodeRequired(node) && node.getIndexIterator() != nullptr) {
      // fixed on one chain entry: the whole subtree lives inside the iterator stored there, so ask it
      out << fw::fmt("{} *= std::get<1>(*{}).iteratedTupleSize(useCache);", previousSizeVar, FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (isNodeRequired(node)) { // these are the fixed nodes, we do not want to iterate over these nodes.
      for (auto& child : node.getChildren()) {
         TemporarySetter tsCS(composedSubtree, node.getComposed() != nullptr ? node.getComposed() : composedSubtree);
         TemporarySetter tsCurrentList(currentList, useHTV == HTVMode::LAZY && composedSubtree != nullptr ? fw::fmt("htv_{}", FTreeUtil(node).iteratorVar()) : fw::get(FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar().dereference()));
         TemporarySetter tsParent(parent, &node);

         apply(*child);
      }
   } else {
      // iterate over these nodes
      TemporarySetter tsIter(loopIterator, fw::fmt("iterSize{}", node.getNodeId()));

      assert(!isNodeRequired(node) || !isNodeRequiredByReferenceIterator(node));
      if (node.getIndexIterator() != nullptr) {
         out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
             << fw::fmt("for (auto {0} = {1}.begin(); !{}.isLast(); ++{0}) {{", FTreeUtil(node).iteratorVar(), currentList) << fw::endl()
             << fw::fmt("    {} += std::get<1>(*{}).iteratedTupleSize(useCache);", vSum, FTreeUtil(node).iteratorVar()) << fw::endl()
             << fw::fmt("}}") << fw::endl()
             << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
      } else if (useHTV == HTVMode::LAZY && node.isLeaf() && composedSubtree != nullptr) {
         auto referenceId = FTreeUtil::getComposedNodeId(*composedSubtree, node);
         if (availableNodes.contains(node.getNodeId())) {
            out << fw::fmt("{} *= 1; // for {}", previousSizeVar, currentList) << fw::endl();
         } else {
            out << fw::fmt("size_t {} = 0;", vSum) << fw::endl();
            if (parent->isRequired(iterator)) {
               auto parentReferenceId = FTreeUtil::getComposedNodeId(*parent->getComposed(), *parent);
               out << fw::fmt("auto copy = std::get<1>(*{});", FTreeUtil(*parent).iteratorVar()) << fw::endl()
                   << fw::fmt("auto htv_{0}Copy = copy.relink{1}(htv_{0});", FTreeUtil(*parent).iteratorVar(), parentReferenceId) << fw::endl();
            } else {
               out << fw::fmt("auto& htv_{0}Copy = htv_{0};", FTreeUtil(*parent).iteratorVar()) << fw::endl();
            }
            out << fw::fmt("for (auto htv_{0} = {1}::begin{2}(htv_{3}Copy); !htv_{0}.isLast(); ++htv_{0}) {{", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedSubtree), referenceId, FTreeUtil(*parent).iteratorVar()) << fw::endl()
                << fw::fmt("  ++{};", vSum) << fw::endl()
                << fw::fmt("}}") << fw::endl()
                << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
         }
      } else if (node.isLeaf()) {
         out << fw::fmt("{} *= {}.size();", previousSizeVar, currentList) << fw::endl();
      } else if (useHTV == HTVMode::LAZY && node.getComposed() != nullptr) {
         out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
             << fw::fmt("for (auto& {} : {}) {{", loopIterator, currentList) << fw::endl()
             << fw::fmt("  {} += std::get<1>({}).iteratedTupleSize(useCache);", vSum, loopIterator) << fw::endl()
             << fw::fmt("}}") << fw::endl()
             << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
      } else if (useHTV == HTVMode::LAZY && composedSubtree != nullptr) {
         auto referenceId = FTreeUtil::getComposedNodeId(*composedSubtree, node);
         out << fw::fmt("size_t {} = 0;", vSum) << fw::endl();
         if (availableNodes.contains(node.getNodeId())) {
            out << fw::fmt("auto htv_{0} = {1}::begin{2}(htv_{3});", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedSubtree), referenceId, FTreeUtil(*parent).iteratorVar()) << fw::endl()
                << fw::fmt("{{");
         } else {
            out << fw::fmt("for (auto htv_{0} = {1}::begin{2}(htv_{3}); !htv_{0}.isLast(); ++htv_{0}) {{", FTreeUtil(node).iteratorVar(), FTreeUtil::getQualifiedHashtableViewName(*composedSubtree), referenceId, FTreeUtil(*parent).iteratorVar()) << fw::endl();
         }

         out << fw::fmt("  size_t {} = 1;", vSize) << fw::endl();
         for (auto& child : node.getChildren()) {
            TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), loopIterator));
            TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);
            TemporarySetter tsParent(parent, &node);
            apply(*child);
         }
         out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl()
             << fw::fmt("}}") << fw::endl()
             << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
      } else {
         out << fw::fmt("size_t {} = 0;", vSum) << fw::endl()
             << fw::fmt("for (auto& {} : {}) {{", loopIterator, currentList) << fw::endl()
             << fw::fmt("  size_t {} = 1;", vSize) << fw::endl();
         for (auto& child : node.getChildren()) {
            TemporarySetter tsCurrentList(currentList, fw::get(FTreeUtil(node).getChildIdx(*child), loopIterator));
            TemporarySetter tsPreviousSizeVar(previousSizeVar, vSize);
            TemporarySetter tsParent(parent, &node);
            apply(*child);
         }
         out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl()
             << fw::fmt("}}") << fw::endl()
             << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
      }
   }
   end_cache_code(node, doCache);
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
