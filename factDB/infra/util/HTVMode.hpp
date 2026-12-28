#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/Setting.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
enum class HTVMode {
   NONE = 0,
   HTV = 1,
   LAZY = 2
};
// ---------------------------------------------------------------------------------------------------
inline static HTVMode getHTVModeSetting() {
   return SettingBase::getSetting<HTVMode>("codegen.factorized.useHTV")->get();
}
// ---------------------------------------------------------------------------------------------------
/// Whether a view's own TopInsert merge holds its lower position as a hash-chain position (`ht`/`lower`/
/// `lowerBegin` on the view iterator) instead of a lower-tree reference. LAZY builds views exactly as HTV does; it
/// differs only in real trees, whose Index nodes hold a chain per list element (ChainList).
constexpr bool viewsUseHTVChains(HTVMode mode) {
   return mode != HTVMode::NONE;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
