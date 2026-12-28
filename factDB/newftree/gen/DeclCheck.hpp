#pragma once
// ---------------------------------------------------------------------------------------------------
#include <cstdint>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen::declcheck {
// ---------------------------------------------------------------------------------------------------
/// Declaration-vs-use check for members one emitter declares and another names (only under FACTDB_IR_VERIFY).
/// Unchecked, a disagreement surfaces as a missing-member error deep in a generated file. Members are named by legacy
/// ids (tree root, iterator, node), unique within one query.
enum class Member : uint8_t { GetIterRef, ///< `FactorizedTable<tree>::FactorizedIterator<iter>::getiter<node>Ref()`
                              HandleSlot }; ///< `hs.iter<node>` in `FactorizedTable<tree>`'s append HandleStorage
/// Starts a query: forgets every recorded declaration and use.
void begin();
void declare(Member member, uint32_t tree, uint32_t iter, uint32_t node);
void use(Member member, uint32_t tree, uint32_t iter, uint32_t node, const char* emitter);
/// Ends a query: every use must name a declared member; each one that does not is printed with the emitter that used
/// it. Counted into `[ir.declared]` at exit.
void end();
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen::declcheck
// ---------------------------------------------------------------------------------------------------
