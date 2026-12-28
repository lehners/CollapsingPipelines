// ---------------------------------------------------------------------------------------------------
#include "bench/chains/ChainsSpec.hpp"
#include <algorithm>
#include <charconv>
#include <fmt/format.h>
// ---------------------------------------------------------------------------------------------------
namespace factDB::chains {
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
/// Reads a positive number at the front of `s` and removes it.
std::optional<size_t> takeNumber(std::string_view& s) {
   size_t value = 0;
   auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
   if (ec != std::errc() || end == s.data() || value == 0) return std::nullopt;
   s.remove_prefix(end - s.data());
   return value;
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
std::optional<ChainsSpec> ChainsSpec::parse(std::string_view spec, size_t rows, std::string* error) {
   auto fail = [&](std::string message) -> std::optional<ChainsSpec> {
      if (error) *error = fmt::format("chains spec \"{}\": {}", spec, message);
      return std::nullopt;
   };

   std::vector<std::string_view> parts;
   for (size_t begin = 0; begin <= spec.size();) {
      auto end = spec.find('-', begin);
      if (end == std::string_view::npos) end = spec.size();
      parts.push_back(spec.substr(begin, end - begin));
      begin = end + 1;
   }

   ChainsSpec result{rows, 0, 0, {}};
   size_t i = 0;
   {
      auto part = parts[i++];
      if (!part.starts_with('L') && !part.starts_with('P')) return fail("must start with L<fanout> or P<fanout>");
      result.bottomInsert = part.starts_with('P');
      part.remove_prefix(1);
      auto fanout = takeNumber(part);
      if (!fanout || !part.empty()) return fail("L and P need a positive number");
      result.fanout = *fanout;
      result.share = *fanout;
   }
   if (i < parts.size() && parts[i].starts_with('m')) {
      auto part = parts[i++];
      part.remove_prefix(1);
      auto share = takeNumber(part);
      if (!share || !part.empty()) return fail("m needs a positive number");
      result.share = *share;
   }
   for (; i < parts.size(); ++i) {
      auto part = parts[i];
      Join join{};
      if (part.starts_with("ti")) {
         join.mode = algebra::JoinMode::TopInsert;
      } else if (part.starts_with("tr")) {
         join.mode = algebra::JoinMode::TopInsert;
         join.rightDeep = true;
      } else if (part.starts_with("bi")) {
         join.mode = algebra::JoinMode::BottomInsert;
      } else {
         return fail(fmt::format("join \"{}\" must start with ti, tr or bi", part));
      }
      part.remove_prefix(2);
      auto fanout = takeNumber(part);
      if (!fanout || part.size() != 1 || (part[0] != 's' && part[0] != 'c' && part[0] != 'k'))
         return fail(fmt::format("join \"{}\" must be {{ti|tr|bi}}<fanout>{{s|c|k}}", parts[i]));
      join.fanout = *fanout;
      join.onChain = part[0] == 'c';
      join.onSharedKey = part[0] == 'k';
      result.joins.push_back(join);
   }

   if (result.joins.size() > maxJoins) return fail(fmt::format("at most {} joins", maxJoins));
   if (rows % result.share != 0) return fail(fmt::format("rows {} is not a multiple of the share {}", rows, result.share));
   return result;
}
// ---------------------------------------------------------------------------------------------------
std::string ChainsSpec::toString() const {
   std::string result = fmt::format("{}{}", bottomInsert ? 'P' : 'L', fanout);
   if (share != fanout) result += fmt::format("-m{}", share);
   for (const auto& join : joins) {
      const char* mode = "ti";
      if (join.rightDeep) mode = "tr";
      if (join.mode == algebra::JoinMode::BottomInsert) mode = "bi";
      char key = 's';
      if (join.onChain) key = 'c';
      if (join.onSharedKey) key = 'k';
      result += fmt::format("-{}{}{}", mode, join.fanout, key);
   }
   return result;
}
// ---------------------------------------------------------------------------------------------------
std::string ChainsSpec::queryName() const {
   auto result = fmt::format("chains_r{}_{}", rows, toString());
   std::replace(result.begin(), result.end(), '-', '_');
   return result;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::chains
// ---------------------------------------------------------------------------------------------------
