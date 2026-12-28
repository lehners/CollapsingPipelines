#include "factDB/newftree/FTree.hpp"
#include "factDB/infra/UnionFind.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/infra/util/ranges.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include <algorithm>
#include <cctype>
#include <stack>
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
FIterator& FTree::createIterator(const OrderedIUSet& ius) {
   return iterators.emplace_back(iterators.size(), ius, *this);
}
// ---------------------------------------------------------------------------------------------------
FIterator& FTree::createSubiterator(const factDB::FIterator& iterator, const factDB::OrderedIUSet& iteratedIUs) {
   auto& iter = iterators.emplace_back(iterators.size(), iteratedIUs, *this);
   iter.setReferencedIterator(iterator);
   return iter;
}
// ---------------------------------------------------------------------------------------------------
// naive root to leaf path: collapses all nodes the iterator requires into the new root, the other nodes become its
// children
void FTree::createRootToLeafPathNaive(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree) {
   const auto& tree = iterator.getOwner();
   newRoot.addIUs(tree.rootNode.getIUs());
   newRoot.registerBeforeNode(tree.rootNode);
   auto flatNodes = iterator.getTransitiveAvailableNodes(getHTVModeSetting());

   std::stack<FNode*> todos;
   for (auto& child : tree.rootNode.getChildren() | views::reverse) {
      todos.push(child.get());
   }
   while (!todos.empty()) {
      auto& cur = *todos.top();
      todos.pop();

      if (cur.isRequired(iterator) || cur.isRequiredByReferenceIterator(iterator)) {
         newRoot.addIUs(cur.getIUs());
         newRoot.registerBeforeNode(cur);

         for (auto& child : cur.getChildren() | views::reverse)
            todos.emplace(child.get());
         // not handled: an index node in a materialized HTV tree, which createRootToLeafPathPaper turns into an owned
         // node
      } else {
         newRoot.addChild(cur, !flatNodes.contains(cur.getNodeId()));
      }
   }
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
/// The node of `tree` holding `pivot`, first in preorder -- the FTree-side twin of ir::IRTree::findByPivot.
const FNode* findByPivot(const FTree& tree, const IU& pivot) {
   std::stack<const FNode*> todos;
   todos.push(&tree.getRootNode());
   while (!todos.empty()) {
      const FNode* cur = todos.top();
      todos.pop();
      if (cur->containsIU(pivot))
         return cur;
      for (auto& c : cur->getChildren() | views::reverse)
         todos.push(c.get());
   }
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `node` of `tree` is backed by a real list, i.e. whether a Reference to it has anything to point at. Follows
/// the node down the merge halves by its pivot IU to a materialized tree (a list) or to a view where it is chain-flat
/// (no list: its rows are the entries of a collapsed hash chain). Mirrors ir::hasOwnStorage.
bool hasRealList(const FTree& tree, const FNode& node, HTVMode mode) {
   const FTree* cur = &tree;
   const FNode* n = &node;
   while (cur->isComposedTree()) {
      if (cur->getChainFlatNodes(mode).contains(n->getNodeId()))
         return false;
      const IU& pivot = *n->getIUs().front();
      const FTree* next = nullptr;
      const FNode* found = nullptr;
      for (const FTree* half : {cur->getTopTree(), cur->getLowerTree()}) {
         if (half != nullptr && (found = findByPivot(*half, pivot)) != nullptr) {
            next = half;
            break;
         }
      }
      if (next == nullptr)
         return true; // no further progress -- assume a list, as for an ordinary node
      cur = next;
      n = found;
   }
   return true;
}
// ---------------------------------------------------------------------------------------------------
bool isViewChainRoot(const FTree& tree, const FNode& node);
// ---------------------------------------------------------------------------------------------------
// The Index node whose LAZY chain `node` of `tree` holds as stored entries: `node` itself, or the Index node a
// Reference ends at through the merge halves (as ir/ResolveLayout.cpp's referencedChainList). nullptr when `node` holds
// no chain, or is a view's own chain seen from inside that view, which keeps its position on its own iterator.
const FNode* realChainIndex(const FTree& tree, const FNode& node, bool reached = false) {
   if (node.type == FNode::Index) {
      if (!tree.isComposedTree())
         return &node;
      if (isViewChainRoot(tree, node))
         return reached ? &node : nullptr;
   } else if (node.type != FNode::Reference) {
      return nullptr;
   }
   if (!tree.wasMerged())
      return nullptr;
   const FNode& target = node.getReferencedNode();
   for (const FTree* half : {tree.getTopTree(), tree.getLowerTree()})
      if (half != nullptr && half->containsNode(target))
         return realChainIndex(*half, target, true);
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
/// The tree among `tree` and its merge halves (transitively) that holds `node` itself, by address: FNode's `==`
/// compares owning nodes, so a Reference to `node` would match it too. Only views are entered below `tree` when
/// `viewsOnly`: a real tree on the way holds the node as storage of its own.
const FTree* findNodeOwner(const FTree& tree, const FNode* node, bool viewsOnly) {
   std::stack<const FNode*> todos;
   todos.push(&tree.getRootNode());
   while (!todos.empty()) {
      const FNode* cur = todos.top();
      todos.pop();
      if (cur == node)
         return &tree;
      for (auto& c : cur->getChildren())
         todos.push(c.get());
   }
   for (const FTree* half : {tree.getTopTree(), tree.getLowerTree()})
      if (const FTree* owner = half != nullptr && (!viewsOnly || half->isComposedTree()) ? findNodeOwner(*half, node, viewsOnly) : nullptr)
         return owner;
   return nullptr;
}
// ---------------------------------------------------------------------------------------------------
/// Whether `node` of `tree` is, or references, a view's own hash chain: the Index node the view's merge inserted. An
/// Index node of a real tree (LAZY: a ChainList per element) is none, nor is a chain reached through a real tree, which
/// stores it itself. When the owner of a referenced Index node cannot be found, the answer is yes.
bool isViewChainRoot(const FTree& tree, const FNode& node) {
   const FNode& target = node.getReferencedNode();
   if (target.type != FNode::Index)
      return false;
   if (&target == &node)
      return tree.isComposedTree() && tree.wasMerged() && tree.getInsertedNode() == &target;
   if (const FTree* owner = findNodeOwner(tree, &target, true))
      return owner->isComposedTree() && owner->wasMerged() && owner->getInsertedNode() == &target;
   return findNodeOwner(tree, &target, false) == nullptr;
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
// create root to leaf path as described in the pseudocode in the paper
void FTree::createRootToLeafPathPaper(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree) {
   const auto& tree = iterator.getOwner();
   newRoot.addIUs(tree.rootNode.getIUs());
   newRoot.registerBeforeNode(tree.rootNode);
   auto htvMode = getHTVModeSetting();
   // The non-required nodes that become a Merged copy rather than a Reference. In a materialized HTV tree a node fixed
   // per index alternative has one element per alternative, so it is flat too (getChainFlatNodes). A view keeps its
   // index nodes, which getChainFlatNodes would count as flat themselves.
   const auto flatNodes = htvMode == HTVMode::HTV && isMaterializedTree ? tree.getChainFlatNodes(htvMode, &iterator) : iterator.getTransitiveAvailableNodes(htvMode);

   // LAZY: the nodes below an Index node the iterator walks. They are positions of that chain's build side, flat where
   // its index iterator fixes them (collectForTree); in a view, only there a flat node's subtree is decided per child.
   std::unordered_set<size_t> belowWalkedChain;
   if (htvMode == HTVMode::LAZY) {
      std::stack<std::pair<const FNode*, bool>> walk;
      walk.emplace(&tree.rootNode, false);
      while (!walk.empty()) {
         const auto [node, below] = walk.top();
         walk.pop();
         if (below)
            belowWalkedChain.insert(node->getNodeId());
         const bool chain = realChainIndex(tree, *node) != nullptr && (node->isRequired(iterator) || node->isRequiredByReferenceIterator(iterator));
         for (auto& child : node->getChildren())
            walk.emplace(child.get(), below || chain);
      }
   }

   struct ParentInfo {
      FNode* newParent;
      FNode& child;
   };
   std::stack<ParentInfo> todos;
   for (auto& child : tree.rootNode.getChildren() | views::reverse) {
      todos.push({&newRoot, *child});
   }
   while (!todos.empty()) {
      auto [newParent, cur] = todos.top();
      todos.pop();

      if (cur.isRequired(iterator) || cur.isRequiredByReferenceIterator(iterator)) {
         assert(flatNodes.contains(cur.getNodeId()));
         auto& newNode = newParent->addToMergedNode(cur);

         for (auto& child : cur.getChildren() | views::reverse)
            todos.emplace(&newNode, *child);
      } else if (htvMode == HTVMode::HTV && isMaterializedTree && cur.getReferencedNode().type == FNode::Index) {
         // HTV, materialized tree: an index node becomes an owned node.
         auto& newNode = newParent->addChild();
         newNode.addIUs(cur.getIUs());
         newNode.registerBeforeNode(cur);

         for (auto& c : cur.getChildren()) {
            todos.emplace(&newNode, *c);
         }
      } else if (htvMode == HTVMode::HTV && isMaterializedTree &&
                 (flatNodes.contains(cur.getNodeId()) || (cur.type != FNode::Reference && !hasRealList(tree, cur, htvMode)))) {
         // HTV, materialized tree: the node is owned because it is flat (one row per position) or has no list a
         // Reference could point at (its rows are the entries of a collapsed chain). Each child is decided on its own:
         // a non-flat child keeps its whole list, and a Reference to an Index node reaches the branch above.
         auto& newNode = newParent->addChild();
         newNode.addIUs(cur.getIUs());
         newNode.registerBeforeNode(cur);

         for (auto& c : cur.getChildren() | views::reverse)
            todos.emplace(&newNode, *c);
      } else if (htvMode == HTVMode::LAZY && (isMaterializedTree || belowWalkedChain.contains(cur.getNodeId())) && flatNodes.contains(cur.getNodeId()) &&
                 (!cur.isLeaf() || cur.type == FNode::Reference)) {
         // LAZY: a flat node the iterator does not require itself (a walked chain's entry fixes it) is owned, also when
         // it is a Reference: it is one value per row. Each child is decided on its own, since the build side need not
         // fix the whole subtree. In a view only nodes below a walked chain qualify: its nodes are positions in its
         // halves, not copies.
         auto& newNode = newParent->addChild();
         newNode.addIUs(cur.getIUs());
         newNode.registerBeforeNode(cur);

         for (auto& c : cur.getChildren() | views::reverse)
            todos.emplace(&newNode, *c);
      } else {
         newParent->addChild(cur, !flatNodes.contains(cur.getNodeId()));
      }
   }
}
// ---------------------------------------------------------------------------------------------------
// select method to generate root to leaf path
void FTree::createRootToLeafPath(const FIterator& iterator, FNode& newRoot, bool isMaterializedTree) {
   if (SettingBase::getSetting<bool>("codegen.factorized.naiveMerge")->get()) {
      createRootToLeafPathNaive(iterator, newRoot, isMaterializedTree);
   } else {
      createRootToLeafPathPaper(iterator, newRoot, isMaterializedTree);
   }
}
// ---------------------------------------------------------------------------------------------------
// merge two f-trees: the merged tree is stored in mergedTree. The Iterators define the required nodes
void FTree::mergeTrees(FTree& mergedTree, const FIterator& iteratorLeft, const FIterator& iteratorRight, algebra::JoinMode mode) {
   assert(mergedTree.getRootNode().getIUs().empty() && mergedTree.getRootNode().getChildren().empty() && "merged tree must be empty at beginning");

   auto& upperIterator = (mode == algebra::JoinMode::BottomInsert) ? iteratorLeft : iteratorRight;
   auto& lowerIterator = (mode == algebra::JoinMode::BottomInsert) ? iteratorRight : iteratorLeft;

   createRootToLeafPath(upperIterator, mergedTree.rootNode, !mergedTree.isComposedTree());
   FNode* insertionPos = &mergedTree.rootNode;
   while (insertionPos->getMergedNode()) {
      insertionPos = insertionPos->getMergedNode();
   }

   if ((getHTVModeSetting() == HTVMode::LAZY || (getHTVModeSetting() == HTVMode::HTV && mergedTree.isComposedTree())) && mode == algebra::JoinMode::TopInsert) {
      insertionPos->addChild(lowerIterator);
   } else {
      auto& insertedNode = insertionPos->addChild();
      createRootToLeafPath(lowerIterator, insertedNode, !mergedTree.isComposedTree());
      if (mode == algebra::JoinMode::BottomInsert) // locks only needed for BI
         insertedNode.getOwningNode().setRequiresLock();
      assert(insertionPos->getMergedNode() == nullptr);
   }

   // link the trees
   mergedTree.topIterator = &upperIterator;
   mergedTree.lowerIterator = &lowerIterator;
   mergedTree.lowerIsHashtableValue = mode == algebra::JoinMode::TopInsert;

   upperIterator.getOwnerWriteable().insertedTree = &mergedTree;
   lowerIterator.getOwnerWriteable().insertedTree = &mergedTree;
}
// ---------------------------------------------------------------------------------------------------
FTree FTree::fromNodes(FNodeOwning nodes) {
   return FTree(std::move(nodes));
}
// ---------------------------------------------------------------------------------------------------
// utility function to print the current tree and all its predecessors in Graphviz
void FTree::printGeneration(FileWriter& out) const {
   std::stack<std::pair<const FTree*, const FTree*>> todos;
   todos.emplace(this, nullptr);

   out << "digraph Trees {" << fw::endl()
       << "node [shape=record, fontsize=10];" << fw::endl()
       << fw::endl();

   while (!todos.empty()) {
      auto [tree, subsequentTree] = todos.top();
      todos.pop();
      if (tree->wasMerged()) {
         todos.emplace(tree->getTopTree(), tree);
         todos.emplace(tree->getLowerTree(), tree);
      }

      auto cn = FTreeTranslator(*tree).classname();
      tree->getRootNode().print(out, true, cn);

      // draw the line to its predecessor (if any)
      if (subsequentTree != nullptr) {
         out << fw::fmt("anchor_{0} -> anchor_{1} [ltail=cluster_{0}, lhead=cluster_{1}];", cn, FTreeTranslator(*subsequentTree).classname()) << fw::endl();
      }
   }

   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
bool FTree::containsIU(const IU& iu) const {
   std::stack<const FNode*> todos;
   todos.emplace(&rootNode);
   while (!todos.empty()) {
      auto* top = todos.top();
      if (top->containsIU(iu))
         return true;
      todos.pop();
      for (auto& child : top->getChildren())
         todos.emplace(child.get());
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
bool FTree::containsNode(const FNode& node) const {
   std::stack<const FNode*> todos;
   todos.emplace(&rootNode);
   while (!todos.empty()) {
      auto* top = todos.top();
      if (*top == node)
         return true;
      todos.pop();
      for (auto& child : top->getChildren())
         todos.emplace(child.get());
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
// collect all IUs hold by the f-representation
IUSet FTree::collectIUs() const {
   IUSet ius;
   std::stack<const FNode*> todos;
   todos.emplace(&rootNode);
   while (!todos.empty()) {
      auto* top = todos.top();
      todos.pop();
      ius = ius.merge(top->getIUs());
      for (auto& child : top->getChildren())
         todos.emplace(child.get());
   }
   return ius;
}
// ---------------------------------------------------------------------------------------------------
const FNode* FTree::getLastMergedNode() const {
   assert(wasMerged() && "UB if nothing inserted");
   const FNode* insertNode = &getRootNode();
   while (insertNode->getMergedNode() != nullptr)
      insertNode = insertNode->getMergedNode();
   return insertNode;
}
// ---------------------------------------------------------------------------------------------------
const FIterator* FTree::getMergingIterator() const {
   if (insertedTree == nullptr)
      return nullptr;
   assert(insertedTree->topIterator != nullptr && insertedTree->lowerIterator != nullptr);
   if (&insertedTree->topIterator->getOwner() == this)
      return insertedTree->topIterator;
   else
      return insertedTree->lowerIterator;
}
// ---------------------------------------------------------------------------------------------------
void FTree::setComposedTree(bool composed) {
   composedTree = composed;
}
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// What a LAZY chain entry pins: the nodes its stored index iterator requires itself, joined into one set, and
// for each of its own required Index nodes, what that chain's entries pin in turn.
void collectChainEntry(infra::UnionFind<IU, IUHash, IUEqual>& iuUnionFind, const FIterator& indexIterator) {
   const auto& required = indexIterator.getRequiredNodeIDs();
   const IU* first = nullptr;
   std::stack<const FNode*> todos;
   todos.emplace(&indexIterator.getOwner().getRootNode());
   while (!todos.empty()) {
      const FNode* node = todos.top();
      todos.pop();
      if (!required.contains(node->getNodeId()))
         continue; // the required nodes are a connected top part of the tree
      for (const IU* iu : node->getIUs()) {
         if (first == nullptr) {
            first = iu;
            [[maybe_unused]] auto a = iuUnionFind.find(*iu);
         } else {
            iuUnionFind.unionSets(*first, *iu);
         }
      }
      // A walked chain on the build side pins in turn what its entries' iterator fixes; nodes below it that the
      // stored iterator steps itself (its own cursor within the inner entry) are fixed by the stored iterator too.
      if (const FNode* chain = realChainIndex(indexIterator.getOwner(), *node); chain != nullptr && chain->getIndexIterator() != nullptr)
         collectChainEntry(iuUnionFind, *chain->getIndexIterator());
      for (auto& child : node->getChildren())
         todos.emplace(child.get());
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void FTree::collectForTree(UnionIU& iuUnionFind, const FIterator* iterator, HTVMode mode) const {
   // Only a view keeps its inputs' positions: its element is a tuple of positions in its halves, so what their
   // iterators fix is fixed in the view too. A real tree is materialized; the iterators that built it fix nothing for a
   // later reader.
   if (wasMerged() && isComposedTree()) {
      getTopTree()->collectForTree(iuUnionFind, getTopIterator(), mode);
      getLowerTree()->collectForTree(iuUnionFind, getLowerIterator(), mode);
   }

   // LAZY: each entry of a real tree's ChainList stores the build side's iterator at one position, so an iterator
   // walking the chain (also one a view inherited) fixes what the stored iterator fixes itself (collectChainEntry). Not
   // for a view's own chain, whose position the view keeps on its own iterator (realChainIndex).
   if (mode == HTVMode::LAZY && iterator != nullptr) {
      std::stack<const FNode*> todos;
      todos.emplace(&rootNode);
      while (!todos.empty()) {
         const FNode* node = todos.top();
         todos.pop();
         if (const FNode* chain = realChainIndex(*this, *node); chain != nullptr && chain->getIndexIterator() != nullptr &&
             (node->isRequired(*iterator) || node->isRequiredByReferenceIterator(*iterator))) {
            collectChainEntry(iuUnionFind, *chain->getIndexIterator());
         }
         for (auto& child : node->getChildren())
            todos.emplace(child.get());
      }
   }

   if (iterator != nullptr) {
      auto transitiveRequiredIUs = iterator->getTransitiveRequiredIUs();
      if (!transitiveRequiredIUs.empty()) {
         auto it = transitiveRequiredIUs.begin();
         auto firstIU = *it;
         [[maybe_unused]] auto a = iuUnionFind.find(**it);
         for (++it; it != transitiveRequiredIUs.end(); ++it)
            iuUnionFind.unionSets(*firstIU, **it);
      }
   }

   switch (mode) {
      case HTVMode::NONE:
         if (wasMerged() && isComposedTree())
            iuUnionFind.unionSets(*getTopIterator()->getIteratedIUs().front(),
                                  *getLowerIterator()->getIteratedIUs().front());
         break;
      case HTVMode::HTV:
         break;
      case HTVMode::LAZY:
         break;
   }
}
// ---------------------------------------------------------------------------------------------------
IUSet FTree::getTransitiveAvailableIUs(HTVMode mode, const FIterator* iterator) const {
   assert(iterator == nullptr || iterator->getOwner() == *this);
   // A tree whose root carries no IU (count(*) over a single scan) has nothing flat to offer.
   if (rootNode.getIUs().empty())
      return {};

   UnionIU iuUnion;
   collectForTree(iuUnion, iterator, mode);

   auto rootID = iuUnion.findConst(*rootNode.getIUs().front());
   IUSet flatIUs;
   for (auto iu : iuUnion.getValues()) {
      if (iuUnion.findConst(*iu) == rootID) {
         flatIUs.insert(iu);
      }
   }
   return flatIUs;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FTree::getChainFlatNodes(HTVMode mode, const FIterator* iterator) const {
   // Returns the nodes that are flat with the root, counting a view's own chain root as flat, too: the nodes behind it
   // that its entries fix are then in the set.
   assert(iterator == nullptr || iterator->getOwner() == *this);
   // As getTransitiveAvailableIUs: an IU-less root has nothing flat, an IU-less node is never flat with it.
   if (rootNode.getIUs().empty())
      return {};

   UnionIU iuUnion;
   collectForTree(iuUnion, iterator, mode);

   std::unordered_set<size_t> result;
   std::stack<const FNode*> todos;
   todos.emplace(&rootNode);
   const IU& rootIU = *getRootNode().getIUs().front();
   while (!todos.empty()) {
      const FNode* curNode = todos.top();
      todos.pop();
      if (curNode->getIUs().empty()) {
         for (auto& c : curNode->getChildren())
            todos.emplace(c.get());
         continue;
      }

      // The referenced node's type, not the node's own: a Reference to an index node is a chain root as well, but does
      // not delegate its `type`. Only a view's own chain is one position per entry; an inherited ChainList (LAZY) holds
      // several entries per position, walked by its before-tree's cursor.
      if (isViewChainRoot(*this, *curNode))
         iuUnion.unionSets(*curNode->getIUs().front(), rootIU);

      // `find`, not `findConst`: collectForTree registers only required IUs, and `find` adds a missing one as its own
      // set. Both sides are looked up per node: a later union can change the representative of root's set.
      if (iuUnion.find(rootIU) == iuUnion.find(*curNode->getIUs().front()))
         result.insert(curNode->getNodeId());

      for (auto& c : curNode->getChildren())
         todos.emplace(c.get());
   }
   return result;
}
// ---------------------------------------------------------------------------------------------------
IUSet FTree::collectComposedAvailableIUs(CollectorMode collectorMode) const {
   auto collectRequiredIUs = [](const FIterator& iterator) {
      auto requiredNodes = iterator.getTransitiveRequiredNodeIDs();
      IUSet ius;
      std::stack<const FNode*> todos;
      todos.emplace(&iterator.getOwner().getRootNode());
      while (!todos.empty()) {
         const FNode* curNode = todos.top();
         todos.pop();
         if (requiredNodes.contains(curNode->getNodeId())) {
            ius += curNode->getIUs();
         }
         for (auto& c : curNode->getChildren())
            todos.emplace(c.get());
      }
      return ius;
   };

   bool topContainsComposedNode = false;
   std::stack<const FNode*> todos;
   todos.emplace(&getTopTree()->getRootNode());
   if (wasMerged()) {
      while (!todos.empty()) {
         auto top = todos.top();
         todos.pop();
         if (top->getComposed() != nullptr) {
            topContainsComposedNode = true;
            break;
         }
         for (auto& child : top->getChildren())
            todos.emplace(child.get());
      }
   }

   if (collectorMode != LazyNodes && isComposedTree() && wasMerged()) {
      auto result = collectRequiredIUs(*getTopIterator());
      result += getTopTree()->collectComposedAvailableIUs(collectorMode);
      if (collectorMode != CollectorMode::OnlyUpper) {
         result += collectRequiredIUs(*getLowerIterator());
         result += getLowerTree()->collectComposedAvailableIUs(collectorMode);
         if (collectorMode == CollectorMode::IgnoreLowerRoots)
            result = result.difference(getLowerTree()->rootNode.getIUs());
      }
      return result;
   } else if (collectorMode == LazyNodes && wasMerged() && (getTopTree()->isComposedTree() || getLowerIterator()->getOwner().isComposedTree() || topContainsComposedNode)) {
      IUSet result;
      if (/*getTopTree()->isComposedTree() ||*/ isComposedTree()) {
         result += collectRequiredIUs(*getTopIterator());
         // upper tree only if composed tree, otherwise this should already be materialized
         result += getTopIterator()->getOwner().collectComposedAvailableIUs(IgnoreLowerRoots);
         result += getTopIterator()->getOwner().collectComposedAvailableIUs(LazyNodes);
      }
      if (getLowerTree()->isComposedTree() || isComposedTree()) {
         result += collectRequiredIUs(*getLowerIterator());
         result += getLowerIterator()->getOwner().collectComposedAvailableIUs(IgnoreLowerRoots);
         result += getLowerIterator()->getOwner().collectComposedAvailableIUs(LazyNodes);
      }
      result = result.difference(getLowerIterator()->getOwner().rootNode.getIUs());
      return result;
   } else {
      return {};
   }
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FTree::iuSet2NodeSet(IUSet ius) const {
   std::unordered_set<size_t> result;
   std::stack<const FNode*> todos;
   todos.emplace(&rootNode);
   while (!todos.empty()) {
      const FNode* curNode = todos.top();
      todos.pop();
      if (!curNode->getIUs().empty() && ius.contains(curNode->getIUs().front())) {
         result.insert(curNode->getNodeId());
      }
      for (auto& c : curNode->getChildren())
         todos.emplace(c.get());
   }
   return result;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FTree::collectUpperTreeNodes() const {
   std::unordered_set<size_t> upperTreeNodes;
   std::stack<std::tuple<bool, const FNode*>> todos;
   todos.emplace(false, &rootNode);

   while (!todos.empty()) {
      auto [recurseAll, node] = todos.top();
      todos.pop();
      upperTreeNodes.insert(node->getNodeId());
      if (recurseAll) {
         for (auto& c : node->getChildren())
            todos.emplace(true, c.get());
      } else if (node->getMergedNode() != nullptr) {
         for (auto& c : node->getChildren())
            todos.emplace(node->getMergedNode() != c.get(), c.get());
      } else { // one child has to be from lower tree, we have to figure out which:
         const FTree& lowerTree = *getLowerTree();
         [[maybe_unused]] bool foundLowerChild = false;
         for (auto& c : node->getChildren()) {
            if (!lowerTree.getRootNode().getIUs().contains(c->getIUs().front()))
               todos.emplace(node->getMergedNode() != c.get(), c.get());
            else
               foundLowerChild = true;
         }
         assert(foundLowerChild);
      }
   }
   return upperTreeNodes;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FTree::collectLowerTreeNodes() const {
   std::unordered_set<size_t> lowerTreeNodes;
   std::stack<const FNode*> todos;
   todos.emplace(getInsertedNode());
   while (!todos.empty()) {
      const auto& cur = *todos.top();
      todos.pop();
      lowerTreeNodes.insert(cur.getNodeId());
      for (auto& c : cur.getChildren())
         todos.push(c.get());
   }

   return lowerTreeNodes;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FTree::collectLostCompositionNodes() const {
   std::unordered_set<size_t> lostCompositionNodes;
   std::stack<const FNode*> todos;
   const FNode* insertedNode = getInsertedNode();
   todos.emplace(insertedNode);
   if (insertedNode->hasLostComposition())
      lostCompositionNodes.insert(insertedNode->getNodeId());
   while (!todos.empty()) {
      const auto& cur = *todos.top();
      todos.pop();

      for (auto& c : cur.getChildren()) {
         if (lostCompositionNodes.contains(cur.getNodeId()) || c->hasLostComposition())
            lostCompositionNodes.insert(c->getNodeId());
         todos.emplace(c.get());
      }
   }
   return lostCompositionNodes;
}
// ---------------------------------------------------------------------------------------------------
namespace {
// Replaces every non-alnum character so an IU's table/column can be used as (part of) a C++ identifier.
std::string sanitizeIdentifier(std::string_view s) {
   std::string result;
   result.reserve(s.size());
   for (char c : s)
      result += (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
   return result;
}
// ---------------------------------------------------------------------------------------------------
// Every IU touched anywhere in `tree`'s merge ancestry, so printConstruction can declare each one exactly
// once regardless of how many trees in the chain reference it.
IUSet collectAncestryIUs(const FTree& tree) {
   IUSet ius = tree.collectIUs();
   if (tree.wasMerged()) {
      ius += collectAncestryIUs(*tree.getTopTree());
      ius += collectAncestryIUs(*tree.getLowerTree());
   }
   return ius;
}
// ---------------------------------------------------------------------------------------------------
// Renders `tree.printConstruction()`'s output: one local `IU`/`FNodeOwning`/`FTree` variable per distinct IU / node /
// (sub)tree, built with the public construction API (as in TestFIterator.cpp).
class ConstructionEmitter {
   FileWriter& out;
   std::unordered_map<const IU*, std::string> iuNames;
   int treeCounter = 0;
   int nodeCounter = 0;
   int iterCounter = 0;

   public:
   explicit ConstructionEmitter(FileWriter& out_) : out(out_) {}

   void declareIUs(const IUSet& ius) {
      // deterministic order, independent of IUSet's hash-based iteration, so re-running the exporter on an
      // unchanged tree produces byte-identical output.
      std::vector<const IU*> sorted(ius.begin(), ius.end());
      std::sort(sorted.begin(), sorted.end(), [](const IU* a, const IU* b) {
         if (a->table != b->table) return a->table < b->table;
         return a->column < b->column;
      });
      for (const IU* iu : sorted) {
         std::string base = "iu_" + sanitizeIdentifier(iu->table.empty() ? iu->column : std::string(iu->table) + "_" + iu->column);
         std::string name = base;
         for (int suffix = 1; std::any_of(iuNames.begin(), iuNames.end(), [&](auto& p) { return p.second == name; }); suffix++)
            name = base + "_" + std::to_string(suffix);
         iuNames.emplace(iu, name);
         // `static`: FNode/FTree store raw `const IU*`s, never owning copies, so an ordinary local would dangle once
         // the enclosing function returns the tree that references it.
         if (iu->table.empty())
            out << fw::fmt("static IU {0}(\"{1}\", factDB::schemac::Type::{2});", name, iu->column, iu->type.toConstructor()) << fw::endl();
         else
            out << fw::fmt("static IU {0}(std::string_view(\"{1}\"), \"{2}\", factDB::schemac::Type::{3});", name, iu->table, iu->column, iu->type.toConstructor()) << fw::endl();
      }
   }

   private:
   std::string iuList(const OrderedIUSet& ius) {
      std::string result = "{";
      bool first = true;
      for (const IU* iu : ius) {
         if (!first) result += ", ";
         first = false;
         result += iuNames.at(iu);
      }
      return result + "}";
   }

   // Throws on the one shape this exporter does not support: an index-backed node (an FNodeIndex, or a Reference
   // to one), which only HTV/LAZY merges create. The emitted construction code has no way to build one.
   static void checkSupported(const FNode& node) {
      if (node.referencesIndexNode())
         throw std::runtime_error("FTree::printConstruction: index-backed nodes are not supported (HTV/LAZY only)");
   }

   void emitChildren(const FNode& node, const std::string& parentVar) {
      for (auto& child : node.getChildren()) {
         checkSupported(*child);
         std::string var = "n" + std::to_string(nodeCounter++);
         out << fw::fmt("auto& {0} = {1}.addChild().addIUs({2});", var, parentVar, iuList(child->getIUs())) << fw::endl();
         emitChildren(*child, var);
      }
   }

   // A tree that was never merged: a plain FNodeOwning built via addChild()/addIUs(). Returns the C++
   // variable name now holding the resulting FTree.
   std::string emitLeafTree(const FTree& tree, bool isTopLevel) {
      checkSupported(tree.getRootNode());
      std::string rootVar = "root" + std::to_string(treeCounter);
      std::string treeVar = "t" + std::to_string(treeCounter);
      treeCounter++;
      out << fw::fmt("FNodeOwning {0};", rootVar) << fw::endl()
          << fw::fmt("{0}.addIUs({1});", rootVar, iuList(tree.getRootNode().getIUs())) << fw::endl();
      emitChildren(tree.getRootNode(), rootVar);
      out << fw::fmt("{0}FTree {1} = FTree::fromNodes(std::move({2}));", isTopLevel ? "" : "static ", treeVar, rootVar) << fw::endl()
          << fw::fmt("{0}.setComposedTree({1});", treeVar, tree.isComposedTree() ? "true" : "false") << fw::endl();
      return treeVar;
   }

   public:
   // Emits `tree`'s full merge ancestry, leaves first, and returns the variable name holding `tree`. Every input tree
   // is `static`: a merged FTree points into its inputs, which must outlive the function. The returned tree is an
   // ordinary local, since `static` would disable the move on return.
   std::string emitTree(const FTree& tree, bool isTopLevel = true) {
      if (!tree.wasMerged())
         return emitLeafTree(tree, isTopLevel);

      std::string topVar = emitTree(*tree.getTopTree(), false);
      std::string lowerVar = emitTree(*tree.getLowerTree(), false);

      std::string topIterVar = "it" + std::to_string(iterCounter++);
      std::string lowerIterVar = "it" + std::to_string(iterCounter++);
      out << fw::fmt("auto& {0} = {1}.createIterator({2});", topIterVar, topVar, iuList(tree.getTopIterator()->getIteratedIUs())) << fw::endl()
          << fw::fmt("auto& {0} = {1}.createIterator({2});", lowerIterVar, lowerVar, iuList(tree.getLowerIterator()->getIteratedIUs())) << fw::endl();

      // Either mode could reproduce the upper/lower assignment by swapping Left/Right, but BottomInsert also calls
      // insertedNode->setRequiresLock(), so the original mode is recovered from that flag.
      bool bottomInsert = tree.getInsertedNode()->needsLock();
      std::string mergedVar = "t" + std::to_string(treeCounter++);
      out << fw::fmt("{0}FTree {1};", isTopLevel ? "" : "static ", mergedVar) << fw::endl();
      if (bottomInsert)
         out << fw::fmt("FTree::mergeTrees({0}, {1}, {2}, factDB::algebra::JoinMode::BottomInsert);", mergedVar, topIterVar, lowerIterVar) << fw::endl();
      else
         out << fw::fmt("FTree::mergeTrees({0}, {1}, {2}, factDB::algebra::JoinMode::TopInsert);", mergedVar, lowerIterVar, topIterVar) << fw::endl();
      out << fw::fmt("{0}.setComposedTree({1});", mergedVar, tree.isComposedTree() ? "true" : "false") << fw::endl();
      return mergedVar;
   }
};
} // namespace
// ---------------------------------------------------------------------------------------------------
void FTree::printConstruction(FileWriter& out) const {
   ConstructionEmitter emitter(out);
   emitter.declareIUs(collectAncestryIUs(*this));
   std::string resultVar = emitter.emitTree(*this);
   out << fw::fmt("return {0};", resultVar) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
