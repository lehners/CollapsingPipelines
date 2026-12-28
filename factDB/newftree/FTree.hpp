#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/JoinMode.hpp"
#include "factDB/infra/UnionFind.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/FIterator.hpp"
#include "factDB/newftree/FNode.hpp"
#include <list>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
namespace algebra {
class TableScan;
} // namespace algebra
// ---------------------------------------------------------------------------------------------------
class FTree {
   friend class FIterator;
   friend class FNodeIndex;
   /// the root node
   FNodeMerged rootNode;
   /// the iterators that are used to access the elements of the tree
   std::list<FIterator> iterators = {};

   /// the tree this tree was merged into, nullptr if none
   FTree* insertedTree = nullptr;

   const FIterator* topIterator = nullptr;
   const FIterator* lowerIterator = nullptr;
   /// Merged by a TopInsert: the lower iterator is the build side, whose iterator every entry of the join's hashtable
   /// stores (a BottomInsert's lower iterator is the probe side, and its hashtable stores insert handles).
   bool lowerIsHashtableValue = false;

   const algebra::TableScan* tableScan = nullptr;
   bool composedTree = true;
   bool generateInsertions = true;

   private:
   explicit FTree(FNodeMerged node) : rootNode(std::move(node)) {}

   public:
   FTree() {}
   FTree(const FTree&) = delete;
   FTree(FTree&& other) = default;
   ~FTree() = default;

   const FNodeMerged& getRootNode() const { return rootNode; }
   FIterator& createIterator(const OrderedIUSet& iteratedIUs);
   FIterator& createSubiterator(const FIterator& iterator, const OrderedIUSet& iteratedIUs);

   bool wasMerged() const { return topIterator != nullptr || lowerIterator != nullptr; }
   const FTree* getInsertedTree() const { return insertedTree; }
   const FIterator* getTopIterator() const { return topIterator; }
   const FIterator* getLowerIterator() const { return lowerIterator; }
   bool isLowerHashtableValue() const { return lowerIsHashtableValue; }
   /// Merged by a BottomInsert: the probe side is inserted below the top tree's elements.
   bool isBottomInsert() const { return wasMerged() && !lowerIsHashtableValue; }
   const FTree* getTopTree() const { return topIterator == nullptr ? nullptr : &topIterator->getOwner(); }
   const FTree* getLowerTree() const { return lowerIterator == nullptr ? nullptr : &lowerIterator->getOwner(); }
   const FIterator* getMergingIterator() const;
   const algebra::TableScan* getTableScan() const { return tableScan; }
   const std::list<FIterator>& getIterators() const { return iterators; }
   std::list<FIterator>& getIteratorsNC() { return iterators; }

   const FNode* getLastMergedNode() const;
   const FNode* getInsertedNode() const { return getLastMergedNode()->getChildren().back().get(); }

   bool operator==(const FTree& other) const { return rootNode == other.rootNode; }

   void print(FileWriter& out = fw::silentCout, bool printNodeId_ = true) const { rootNode.print(out, printNodeId_); }
   void printGeneration(FileWriter& out = fw::silentCout) const;
   void printConstruction(FileWriter& out = fw::silentCout) const;
   bool containsIU(const IU& iu) const;
   bool containsNode(const FNode& node) const;
   IUSet collectIUs() const;
   bool isComposedTree() const { return composedTree; }

   static void createRootToLeafPath(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree);
   static void mergeTrees(FTree& mergedTree, const FIterator& leftIterator, const FIterator& rightIterator, algebra::JoinMode mode);
   static FTree fromNodes(FNodeOwning nodes);
   void setTableScan(const algebra::TableScan& ts) { tableScan = &ts; }
   void setComposedTree(bool composed = true);
   enum CollectorMode {
      All,
      OnlyUpper,
      IgnoreLowerRoots,
      LazyNodes
   };

   IUSet getTransitiveAvailableIUs(HTVMode mode, const FIterator* iterator = nullptr) const;
   std::unordered_set<size_t> getTransitiveAvailableNodes(HTVMode mode, const FIterator* iterator = nullptr) const { return iuSet2NodeSet(getTransitiveAvailableIUs(mode, iterator)); }
   std::unordered_set<size_t> getChainFlatNodes(HTVMode mode, const FIterator* iterator = nullptr) const;
   [[deprecated]] IUSet collectComposedAvailableIUs(CollectorMode mode = All) const;
   [[deprecated]] std::unordered_set<size_t> collectComposedAvailableNodes(CollectorMode mode = All) const { return iuSet2NodeSet(collectComposedAvailableIUs(mode)); }
   std::unordered_set<size_t> collectUpperTreeNodes() const;
   std::unordered_set<size_t> collectLowerTreeNodes() const;
   std::unordered_set<size_t> collectLostCompositionNodes() const;

   private:
   static void createRootToLeafPathNaive(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree);
   static void createRootToLeafPathPaper(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree);

   std::unordered_set<size_t> iuSet2NodeSet(IUSet) const;

   using UnionIU = infra::UnionFind<IU, IUHash, IUEqual>;
   void collectForTree(UnionIU& iuUnionFind, const FIterator* iterator, HTVMode mode) const;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------