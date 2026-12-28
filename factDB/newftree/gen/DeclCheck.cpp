#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/ir/VerifyEnabled.hpp"
#include <iostream>
#include <set>
#include <tuple>
#include <vector>
// ---------------------------------------------------------------------------------------------------
using namespace factDB::gen::declcheck;
// ---------------------------------------------------------------------------------------------------
namespace {
using Key = std::tuple<Member, uint32_t, uint32_t, uint32_t>;
struct Use {
   Key key;
   const char* emitter;
};
struct State {
   std::set<Key> declared;
   std::vector<Use> uses;
   size_t checked = 0;
   size_t mismatches = 0;
   ~State() {
      if (checked != 0)
         std::cout << "[ir.declared] uses checked: " << checked << ", mismatches: " << mismatches << std::endl;
   }
};
State state;
const char* memberName(Member m) { return m == Member::GetIterRef ? "getiter<N>Ref()" : "hs.iter<N>"; }
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::declcheck::begin() {
   state.declared.clear();
   state.uses.clear();
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::declcheck::declare(Member member, uint32_t tree, uint32_t iter, uint32_t node) {
   if (ir::verifyEnabled())
      state.declared.emplace(member, tree, iter, node);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::declcheck::use(Member member, uint32_t tree, uint32_t iter, uint32_t node, const char* emitter) {
   if (ir::verifyEnabled())
      state.uses.push_back({{member, tree, iter, node}, emitter});
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::declcheck::end() {
   if (!ir::verifyEnabled())
      return;
   for (const Use& u : state.uses) {
      ++state.checked;
      if (state.declared.contains(u.key))
         continue;
      ++state.mismatches;
      const auto& [member, tree, iter, node] = u.key;
      std::cout << "[ir.declared] " << u.emitter << " uses " << memberName(member) << " " << node << " of FactorizedTable" << tree;
      if (member == Member::GetIterRef)
         std::cout << "::FactorizedIterator" << iter;
      else
         std::cout << "'s HandleStorage";
      std::cout << ", which is not declared" << std::endl;
   }
   begin();
}
// ---------------------------------------------------------------------------------------------------
