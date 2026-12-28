#pragma once
// ---------------------------------------------------------------------------------------------------
#include <cstdlib>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Whether the IR self-checks run (`[ir.verify]`, `[ir.composition]`, `[ir.cursors]`, `[ir.deferred]`,
/// `[ir.chainOwners]`, `[ir.sharedLists]`): set FACTDB_IR_VERIFY in the environment, which `scripts/sweep.sh
/// --ir-verify` does. Each check prints its counters at exit; generated output is unaffected.
inline bool verifyEnabled() {
   static const bool enabled = std::getenv("FACTDB_IR_VERIFY") != nullptr;
   return enabled;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
