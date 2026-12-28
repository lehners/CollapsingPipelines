#pragma once
// ---------------------------------------------------------------------------------------------------
#include <string_view>
// ---------------------------------------------------------------------------------------------------
namespace factDB::infra::list {
// ---------------------------------------------------------------------------------------------------
enum ListTypeEnum {
   ChunkedList,
   LinkedList,
   TbbConcurrentVector,
   InlineConcurrentVector,
   TLSDequeList,
   TLFastDequeList,
   TbbTLFastDequeList,
   FastDequeEnum,
   FastDequeEnumInlining,
   STLVector,
   STLDeque,
   ChainListEnum,
   Auto
};
// ---------------------------------------------------------------------------------------------------
std::string_view toString(ListTypeEnum lte);
// ---------------------------------------------------------------------------------------------------
std::string toClassName(ListTypeEnum lte, bool owning);
// ---------------------------------------------------------------------------------------------------
bool hasLock(ListTypeEnum val);
// ---------------------------------------------------------------------------------------------------
/// Every list of this type has its lock built in (FastDeque), so no `Lockable` variant is needed.
bool hasBuiltInLock(ListTypeEnum val);
// ---------------------------------------------------------------------------------------------------
bool hasReversedIterator(ListTypeEnum val);
// ---------------------------------------------------------------------------------------------------
bool shouldCompactLastChunk(ListTypeEnum val);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::infra::list
// ---------------------------------------------------------------------------------------------------