#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct InsertAsChildHTVLazy : public FNodeGenerator {
   const FTree* mergedFTree;

   InsertAsChildHTVLazy(FileWriter& o, const FTree& mergedFTree_)
      : FNodeGenerator(o), mergedFTree(&mergedFTree_) {
   }

   void visit(const FNodeOwning&) override { unreachable(); }
   void visitRoot(const FNodeMerged& node) override;
};
// ---------------------------------------------------------------------------------------------------
// Since the handle is only owned by us and nobody can access it, it should be safe to use single-threaded containers.
inline void InsertAsChildHTVLazy::visitRoot(const FNodeMerged& /*node*/) {
   assert(mergedFTree->getLastMergedNode() != nullptr && mergedFTree->getInsertedNode() != nullptr);
   FTreeUtil treeUtil(*mergedFTree->getLastMergedNode());
   auto childIdx = treeUtil.getChildIdx(*mergedFTree->getInsertedNode());
   out << fw::fmt("void insertAsChildHTVLazy(const {}& parentHandle, {} toInsert) {{", treeUtil.iteratorType(), FTreeUtil::getQualifiedHashtableViewName(*mergedFTree->getLowerIterator())) << fw::endl()
       << fw::fmt("  std::lock_guard locked(std::get<{}>(*parentHandle));", childIdx) << fw::endl()
       << fw::fmt("  std::get<{}>(*parentHandle).lockedEmplaceBack(0, toInsert);", childIdx) << fw::endl()
       << fw::fmt("}}") << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
