#include "factDB/newftree/FIterator.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/UnionFind.hpp"
#include "factDB/newftree/FTree.hpp"
#include <stack>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
FIterator::FIterator(size_t iteratorIdP, const OrderedIUSet& iteratedIUs_, FTree& owner_) : iteratorID(iteratorIdP), iteratedIUs(iteratedIUs_), owner(owner_) {
   // find set of required nodes: the root, all nodes which contain an iterated IU, and all ancestors of such nodes

   if constexpr (debugMode) {
      for ([[maybe_unused]] auto& iu : iteratedIUs_) {
         assert(owner_.containsIU(*iu));
      }
   }

   // traverse ftree to collect the required node IDs
   std::stack<std::pair<FNode&, bool>> todos;
   todos.emplace(owner.rootNode, false);
   requiredNodeIDs.insert(owner_.rootNode.getNodeId());

   auto checkIfRequired = [&](auto& curNode) {
      // check if any child is already required
      for (auto& child : curNode.getChildren()) {
         if (requiredNodeIDs.contains(child->getNodeId())) {
            // if so, the parent is also required
            requiredNodeIDs.insert(curNode.getNodeId());
            return true; // skip this node, as it is already required
         }
      }

      // check if the current node contains an iterated IU
      for (const auto& iu : iteratedIUs) {
         if (curNode.containsIU(iu)) {
            requiredNodeIDs.insert(curNode.getNodeId());
            return true;
         }
      }
      return false;
   };

   // do DFS postorder traversal through the tree
   while (!todos.empty()) {
      auto& [curNode, visited] = todos.top();
      if (!visited) {
         for (auto& child : curNode.getChildren()) {
            todos.emplace(*child, false);
         }
         visited = true;
      } else {
         checkIfRequired(curNode);
         todos.pop();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
bool FIterator::hasReferencedIterator() const {
   return referencedIterator != nullptr || owner.getTableScan() != nullptr;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<std::size_t> FIterator::getTransitiveRequiredNodeIDs() const {
   if (referencedIterator == nullptr) {
      return requiredNodeIDs;
   } else {
      auto result = referencedIterator->getTransitiveRequiredNodeIDs();
      result.insert(requiredNodeIDs.begin(), requiredNodeIDs.end());
      return result;
   }
}
// ---------------------------------------------------------------------------------------------------
IUSet FIterator::getTransitiveRequiredIUs() const {
   // returns all IUs of transitively required nodes
   auto transitiveRequiredNodes = getTransitiveRequiredNodeIDs();
   IUSet ius;
   std::stack<const FNode*> todos;
   todos.emplace(&owner.getRootNode());
   while (!todos.empty()) {
      const FNode* curNode = todos.top();
      todos.pop();
      if (transitiveRequiredNodes.contains(curNode->getNodeId())) {
         ius += curNode->getIUs();
      }
      for (auto& c : curNode->getChildren())
         todos.emplace(c.get());
   }
   return ius;
}
// ---------------------------------------------------------------------------------------------------
std::unordered_set<size_t> FIterator::getTransitiveAvailableNodes(HTVMode mode) const {
   return owner.getTransitiveAvailableNodes(mode, this);
}
// ---------------------------------------------------------------------------------------------------