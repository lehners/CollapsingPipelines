#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/IUSet.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include <set>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
class FTree;
// ---------------------------------------------------------------------------------------------------
class FIterator {
   std::size_t iteratorID;
   OrderedIUSet iteratedIUs;
   /// Set on a join's build-side iterator, the one its hashtable stores per entry: the join's left key columns, in the
   /// order of the hashtable's key tuple. Not `iteratedIUs`: a filter below the join adds its columns to those.
   OrderedIUSet hashKeyIUs;
   FTree& owner;

   const FIterator* referencedIterator = nullptr;

   std::unordered_set<std::size_t> requiredNodeIDs;

   public:
   FIterator(size_t iteratorId, const OrderedIUSet& iteratedIUs_, FTree& owner_);

   size_t getIteratorID() const { return iteratorID; }

   void setReferencedIterator(const FIterator& iter) { referencedIterator = &iter; }
   bool hasReferencedIterator() const;
   const FIterator& getReferencedIterator() const { return *referencedIterator; }
   const FIterator* getReferencedIteratorPtr() const { return referencedIterator; }

   const std::unordered_set<std::size_t>& getRequiredNodeIDs() const { return requiredNodeIDs; }
   std::unordered_set<std::size_t> getTransitiveRequiredNodeIDs() const;
   IUSet getTransitiveRequiredIUs() const;
   std::unordered_set<size_t> getTransitiveAvailableNodes(HTVMode mode) const;
   const OrderedIUSet& getIteratedIUs() const { return iteratedIUs; }
   void setHashKeyIUs(const OrderedIUSet& keys) { hashKeyIUs = keys; }
   const OrderedIUSet& getHashKeyIUs() const { return hashKeyIUs; }

   const FTree& getOwner() const { return owner; }
   FTree& getOwnerWriteable() const { return owner; }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------