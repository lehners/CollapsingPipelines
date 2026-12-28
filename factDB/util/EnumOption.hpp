#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/SettingParser.hpp"
#include "factDB/util/CommandLine.hpp"
#include <ostream>
#include <type_traits>
// ---------------------------------------------------------------------------------------------------
namespace factDB::commandLine {
// ---------------------------------------------------------------------------------------------------
/// Command line parser for enums, backed by a settinghelper::EnumParser.
/// Lets a commandLine::Option reuse the very same parser that is registered for a Setting, e.g.
///    commandLine::Option<HTVMode, EnumOption<HTVMode, &htvModeParser>> htv;
/// Parser is taken as `auto*` and not as `const SettingParser<T>*`, because a derived to base
/// conversion is not allowed for a non type template parameter.
template <typename T, auto* Parser>
   requires std::is_convertible_v<decltype(Parser), const SettingParser<T>*>
struct EnumOption {
   static constexpr bool argRequired = true;

   static bool parse(std::ostream& out, T& value, const std::string_view* arg) {
      if (!arg || !Parser->parse(value, *arg)) {
         out << "Invalid value '" << (arg ? *arg : std::string_view{}) << "'. Valid values: " << Parser->parserDescription() << std::endl;
         return false;
      }
      return true;
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::commandLine
// ---------------------------------------------------------------------------------------------------
