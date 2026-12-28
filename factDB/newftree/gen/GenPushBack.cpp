#include "factDB/newftree/gen/GenPushBack.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/infra/list/ListTypeEnum.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <algorithm>
#include <ranges>
#include <stdexcept>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// PBEnum<N>: an alias of the before-tree's enum when the node stands for exactly one before-tree node, else a fresh
// enum of its own IUs. Below a Reference the nodes are the before-tree's own (same ids), so they alias themselves;
// a view node takes its single resolved alias target from the layout (ViewCursor/ViewAlias with one ref).
void emitEnum(const IRProgram& program, const IRTree& tree, NodeRef ref, const IRLayout& nodeLayout, bool belowReference, FileWriter& out) {
   const IRNode& node = program[ref];
   if ((nodeLayout.kind == IRLayout::Kind::ViewCursor || nodeLayout.kind == IRLayout::Kind::ViewAlias) && nodeLayout.refs.size() == 1) {
      const IRTree& usedTree = program[nodeLayout.typedAgainst];
      const IRNode& otherNode = program[nodeLayout.refs.front()];
      out << fw::fmt("using {} = {}::{};", pbEnum(node), treeName(usedTree), pbEnum(otherNode)) << fw::endl()
          << fw::fmt("using enum {}::{};", treeName(usedTree), pbEnum(otherNode)) << fw::endl();
   } else if (belowReference || node.collectedNodes.size() == 1) {
      const NodeRef other = belowReference ? ref : node.collectedNodes.front();
      const TreeRef usedTree = program.owningHalf(tree.self, other);
      // `other` may be several merges back while `usedTree` is an immediate half: name it in that half's numbering.
      const NodeRef translatedOther = program.translate(other, usedTree);
      const IRNode& otherNode = program[translatedOther.valid() ? translatedOther : other];
      out << fw::fmt("using {} = {}::{};", pbEnum(node), treeName(program[usedTree]), pbEnum(otherNode)) << fw::endl()
          << fw::fmt("using enum {}::{};", treeName(program[usedTree]), pbEnum(otherNode)) << fw::endl();
   } else {
      out << fw::pushSeparator(", ")
          << fw::fmt("enum {} {{ {} }};", pbEnum(node), fw::iter(node.ius)) << fw::endl()
          << fw::endl() << fw::popSeparator();
   }
}
// ---------------------------------------------------------------------------------------------------
// The push_back function of a node that owns its storage (thread-local root storage and locking as the list
// container needs).
void emitFunction(const IRProgram& program, const IRTree& tree, NodeRef ref, const LayoutMap& layout, FileWriter& out) {
   const IRNode& node = program[ref];
   const bool isRoot = ref == tree.root;
   const auto listType = SettingBase::getSetting<infra::list::ListTypeEnum>("codegen.factorized.listType")->get();
   const bool doTlsLists = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();

   auto paramList = fw::iter(node.ius | std::views::transform([](const IU* iu) { return fw::fmt("const {}& {}", iu->type.toString(), iu); }));

   if (doTlsLists && isRoot) {
      out << fw::fmt("{0}::reference local() {{ return cl.local(); }}", listTypeName(node)) << fw::endl()
          << fw::fmt("{0}::Iterator push_back({1}, {2}, {0}::reference local) {{", listTypeName(node), pbEnum(node), paramList) << fw::endl();
      if (listType == infra::list::TLFastDequeList || listType == infra::list::TbbTLFastDequeList ||
          listType == infra::list::FastDequeEnum || listType == infra::list::FastDequeEnumInlining) {
         out << fw::fmt("{0}::Iterator handle = cl.emplace_back(local);", listTypeName(node)) << fw::endl();
      } else {
         out << "local.emplace_back();" << fw::endl()
             << fw::fmt("{0}::Iterator handle(cl.list.begin(), local.end() - 1);", listTypeName(node)) << fw::endl();
      }
   } else {
      auto handleParameter = isRoot ? fw::nop() : fw::fmt("{}::ElementType& parentHandle, ", listTypeName(program[node.parent]));
      auto currentList = isRoot ? FWContainer("cl") : fw::fmt("std::get<{}>(parentHandle)", childSlot(program, layout, node.parent, ref));
      const bool locked = infra::list::hasLock(listType) && node.needsLock;
      out << fw::fmt("{}::Iterator push_back({}{}, {}) {{", listTypeName(node), handleParameter, pbEnum(node), paramList) << fw::endl()
          << fw::condition(locked, fw::fmt("auto locked = std::lock_guard({});", currentList)) << fw::endl_non_empty()
          << fw::fmt("auto handle = {}.{}();", currentList, locked ? "lockedEmplaceBack" : "emplace_back") << fw::endl();
   }

   const auto& slots = layout.at(ref).slots;
   for (size_t i = 0; i != node.ius.size(); ++i)
      out << fw::fmt("std::get<{}>(*handle) = {};", slots.ius[i], node.ius[i]) << fw::endl();
   out << "return handle;" << fw::endl()
       << "}" << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// Walks the tree emitting each node's enum and, where it owns storage and `emitBodies` (false for a view), its
// push_back -- else a placeholder comment. A Reference (or a real tree's Index) node and all below it get only the
// enum.
void emit(const IRProgram& program, const IRTree& tree, NodeRef ref, const LayoutMap& layout, bool belowReference, bool emitBodies, FileWriter& out) {
   const IRNode& node = program[ref];
   // A real tree's Index node (LAZY) is a boundary like a Reference: insertAsChild fills its ChainList whole.
   const bool crossesIntoReference = node.kind == IRNode::Kind::Reference || (node.kind == IRNode::Kind::Index && !tree.isComposed);
   emitEnum(program, tree, ref, layout.at(ref), belowReference, out);
   if (!belowReference && !crossesIntoReference) {
      if (emitBodies)
         emitFunction(program, tree, ref, layout, out);
      else
         out << fw::fmt("// pushback not generated for children of reference node ({}) or HTV", pbEnum(node)) << fw::endl() << fw::endl();
   }
   // Nothing else is printed for a node below the boundary, in either mode.
   for (NodeRef child : node.children)
      emit(program, tree, child, layout, belowReference || crossesIntoReference, emitBodies, out);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genPushBack(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   emit(program, tree, tree.root, layout, false, true, out);
}
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genViewPushBack(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   emit(program, tree, tree.root, layout, false, false, out);
}
// ---------------------------------------------------------------------------------------------------
