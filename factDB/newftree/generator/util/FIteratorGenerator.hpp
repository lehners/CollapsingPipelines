#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FIterator.hpp"
#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
// Describes one generated `struct Iterate<N> : ReferenceIterator<...>` -- a node whose traversal is
// delegated to an iterator of a previously built tree. Every such node is emitted through
// FIteratorGenerator::emitReferenceStruct, so the shape (and in particular how the id of the node in
// the referenced tree is derived) lives in exactly one place.
struct ReferenceStructSpec {
   const FNode* node = nullptr;
   const FNode* parent = nullptr;
   // Qualified name of the referenced iterator/hashtable-view, e.g. "FactorizedTable7::FactorizedIterator0".
   FWContainer baseIterator;
   // Id under which `baseIterator` declares the Iterate<...> that this node delegates to.
   size_t referenceID = 0;
   // Expression handed to the ReferenceIterator base in the parent constructor, e.g. "parent.refCursor()".
   FWContainer parentCtorArg;
   // Additional constructors, emitted verbatim after the parent constructor.
   std::vector<FWContainer> extraCtors = {};

   bool defaultCtor = false; // `Iterate<N>() = default;`
   bool listTypeCtor = false; // `Iterate<N>(const ListType<N>::Iterator&)`
   bool relink = false; // `Iterate<N> relink<N>(const Iterate<N>&)`
   bool begin = true; // `static auto begin<N>(const Iterate<P>&)`
};
// ---------------------------------------------------------------------------------------------------
struct FIteratorGenerator : public FNodeGenerator {
   const FIterator& iterator;
   FIteratorGenerator(FileWriter& o, const FIterator& iter) : FNodeGenerator(o), iterator(iter){};

   bool isNodeRequired(const FNode& node) const;
   bool isNodeRequiredByReferenceIterator(const FNode& node) const;
   bool isNodeInIteratorContained(const FNode& node) const;
   std::unordered_set<size_t> inIteratorContainedIDs() const;
   bool hasRequiredChild(const FNode& node) const;
   bool hasNotRequiredChild(const FNode& node) const;
   bool hasChildNotRequiredByReferenceIterator(const FNode& node, bool checkIteratedIUs = true) const;
   void recurseRequiredChildren(const FNode& node);
   void recurseNotRequiredChildren(const FNode& node);
   void enumerateRequiredChildren(const FNode& node, size_t& id);

   bool containsFreeNodeInSubtree(const FNode& node) const;

   // Qualified name of the iterator this tree's nodes delegate to -- a hashtable view if the merging
   // iterator's tree is composed, otherwise a plain iterator.
   FWContainer mergingIteratorName(bool isUpperTree) const;
   void emitReferenceStruct(const ReferenceStructSpec& spec, std::source_location location = std::source_location::current());

   fw::FileWriter& gen();
};
// ---------------------------------------------------------------------------------------------------
FileWriter& operator<<(FileWriter& fw, FIteratorGenerator&& fig);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
