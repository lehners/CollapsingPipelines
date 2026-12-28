#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/IUSet.hpp"
#include "factDB/newftree/ir/IRRef.hpp"
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
class FIterator;
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// A traversal over one IRTree: the IUs it iterates and the nodes it requires and fixes, with typed ids. The
/// resolved per-node facts (layout, cursor) are IRResolution's.
struct IRIterator {
   IterRef self;

   OrderedIUSet iteratedIUs;
   /// A join's build-side iterator only (FIterator::getHashKeyIUs): the key columns of the hashtable that stores it, the
   /// key type of every view or ChainList over that hashtable. Empty for any other iterator.
   OrderedIUSet hashKeyIUs;
   /// The nodes this iterator requires (FIterator::getRequiredNodeIDs).
   std::vector<NodeRef> required;
   /// The nodes this iterator fixes per position: the FTree's flat set for it (FIterator::getTransitiveAvailableNodes),
   /// a superset of `required`. The derivation decides from the same set whether a copy holds a node flat, so answers
   /// from here cannot disagree with the trees.
   std::unordered_set<NodeRef> fixed;
   /// The iterator this one is a subiterator of; invalid if none.
   IterRef referenced;

   size_t legacyId = 0; // FIterator::getIteratorID(), used in generated names
   const FIterator* origin = nullptr;

   [[nodiscard]] bool isRequired(NodeRef node) const {
      return std::find(required.begin(), required.end(), node) != required.end();
   }
   [[nodiscard]] bool isFixed(NodeRef node) const { return fixed.contains(node); }
};
// ---------------------------------------------------------------------------------------------------
/// The key columns of the hashtable that stores `iter` per entry; throws for an iterator no join stores, so a key type
/// is never taken from what the iterator happens to iterate.
[[nodiscard]] inline const OrderedIUSet& hashKeyIUsOrThrow(const IRIterator& iter, const char* emitter) {
   if (iter.hashKeyIUs.empty())
      throw std::logic_error(std::string(emitter) + ": iterator " + std::to_string(iter.legacyId) + " is used as a hashtable value, but no join recorded its key columns (FIterator::setHashKeyIUs)");
   return iter.hashKeyIUs;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
