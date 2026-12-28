#pragma once
// ---------------------------------------------------------------------------------------------------
#include <cstdint>
#include <functional>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
// Typed references into an IRProgram. Each carries its tree and none converts from a bare integer, so using one tree's
// node id in another is a compile error, not a template error deep in a generated file.
// ---------------------------------------------------------------------------------------------------
inline constexpr uint32_t invalidIdx = ~uint32_t(0);
// ---------------------------------------------------------------------------------------------------
struct TreeRef {
   uint32_t idx = invalidIdx;

   [[nodiscard]] bool valid() const { return idx != invalidIdx; }
   bool operator==(const TreeRef&) const = default;
};
// ---------------------------------------------------------------------------------------------------
struct NodeRef {
   uint32_t tree = invalidIdx;
   uint32_t idx = invalidIdx;

   [[nodiscard]] bool valid() const { return tree != invalidIdx && idx != invalidIdx; }
   [[nodiscard]] TreeRef owner() const { return TreeRef{tree}; }
   bool operator==(const NodeRef&) const = default;
};
// ---------------------------------------------------------------------------------------------------
struct IterRef {
   uint32_t tree = invalidIdx;
   uint32_t idx = invalidIdx;

   [[nodiscard]] bool valid() const { return tree != invalidIdx && idx != invalidIdx; }
   [[nodiscard]] TreeRef owner() const { return TreeRef{tree}; }
   bool operator==(const IterRef&) const = default;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
template <>
struct std::hash<factDB::ir::TreeRef> {
   size_t operator()(const factDB::ir::TreeRef& r) const noexcept { return std::hash<uint32_t>{}(r.idx); }
};
template <>
struct std::hash<factDB::ir::NodeRef> {
   size_t operator()(const factDB::ir::NodeRef& r) const noexcept { return (size_t(r.tree) << 32) ^ r.idx; }
};
template <>
struct std::hash<factDB::ir::IterRef> {
   size_t operator()(const factDB::ir::IterRef& r) const noexcept { return (size_t(r.tree) << 32) ^ r.idx; }
};
// ---------------------------------------------------------------------------------------------------
