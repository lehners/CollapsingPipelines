#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/generator/util/FTreeTraversal.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct FNodeSize : public FTreeTraversalGenerator {
   friend struct IteratedTupleSize;

   protected:
   FWContainer previousSizeVar = "totalSize";

   public:
   FNodeSize(FileWriter& o) : FTreeTraversalGenerator(o) {};

   void visitRoot(const FNodeMerged& node) override;
   TemporarySetterVector loopChildren(stage curStage, const FNode& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void FNodeSize::visitRoot(const FNodeMerged& node) {
   out << "size_t size() const {" << fw::endl()
       << fw::fmt("size_t {} = 1;", previousSizeVar) << fw::endl();
   visit(node.getOwningNode());
   out << fw::fmt("return {};", previousSizeVar) << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline FNodeSize::TemporarySetterVector FNodeSize::loopChildren(stage curStage, const FNode& node) {
   FWContainer vSize = fw::fmt("size{}", node.getNodeId());
   FWContainer vSum = fw::fmt("sum{}", node.getNodeId());
   switch (curStage) {
      case prepare:
         if (node.isLeaf() && node.getIndexIterator() == nullptr) {
            out << fw::fmt("{} *= {}.size();", previousSizeVar, currentList) << fw::endl();
            doLoop = false;
         } else {
            out << fw::fmt("size_t {} = 0;", vSum) << fw::endl();
         }
         break;
      case prepareLoop:
         if (node.getIndexIterator() != nullptr || (getHTVModeSetting() == HTVMode::LAZY && node.getComposed() != nullptr)) { // todo must ensure that in no HTV case this is not triggered
            out << fw::fmt("size_t {} = std::get<1>({}).iteratedTupleSize(false);", vSize, loopIterator) << fw::endl();
            doLoop = false; // do not recurse into children
         } else {
            out << fw::fmt("size_t {} = 1;", vSize) << fw::endl();
         }
         break;
      case beforeApply: {
         TemporarySetterVector ret;
         ret.push_back(TemporarySetterBase::create(previousSizeVar, std::move(vSize)));
         return ret;
      }
      case afterApply: break;
      case finalizeLoop:
         out << fw::fmt("  {} += {};", vSum, vSize) << fw::endl();
         break;
      case finalize:
         // an index node is a leaf here, but it still looped over its chain: without the multiplication its
         // sum would be computed and then dropped
         if (!node.isLeaf() || node.getIndexIterator() != nullptr)
            out << fw::fmt("{} *= {};", previousSizeVar, vSum) << fw::endl();
         doLoop = true;
         break;
   }
   return {};
}
// ---------------------------------------------------------------------------------------------------
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
