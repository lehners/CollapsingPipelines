#ifndef H_FACTDB_FACTDB_INFRA_TUPLEHASH_HPP
#define H_FACTDB_FACTDB_INFRA_TUPLEHASH_HPP
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/types/Integer.hpp"
#include <concepts>
#include <cstdint>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
namespace detail {
template <typename T>
inline uint64_t columnBits(const T& column) {
   if constexpr (std::integral<T>)
      return static_cast<uint64_t>(column);
   else
      return static_cast<uint64_t>(column.value);
}
} // namespace detail
// ---------------------------------------------------------------------------------------------------
/// Hash of one output tuple for the output sink's checksum (`codegen.outputSink`). The sink adds these up with
/// wrap-around, so the checksum does not depend on the order the tuples are enumerated in -- which differs between
/// modes and between parallel runs -- but it does depend on the column order, which every mode takes from the query's
/// FROM list. Cheap on purpose (one multiply per column, a 64-bit finalizer per tuple): the sink must measure the
/// enumeration, not the hashing.
template <typename... Columns>
inline uint64_t tupleHash(const Columns&... columns) {
   uint64_t h = 0;
   ((h = (h + detail::columnBits(columns)) * 0x9E3779B97F4A7C15ull), ...);
   // murmur3's fmix64: spreads every input bit over the whole word, so the sum of two tuples' hashes cannot cancel in
   // the low bits the way the plain products would.
   h ^= h >> 33;
   h *= 0xff51afd7ed558ccdull;
   h ^= h >> 33;
   h *= 0xc4ceb9fe1a85ec53ull;
   h ^= h >> 33;
   return h;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
#endif // H_FACTDB_FACTDB_INFRA_TUPLEHASH_HPP
