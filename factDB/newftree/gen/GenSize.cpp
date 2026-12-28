#include "factDB/newftree/gen/GenSize.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// A node's contribution to the tuple count, given its list and the product variable: a leaf multiplies in its length,
// anything else the sum of its subtrees over the list's entries. The root is the same with the tree's container.
void emitNode(const IRProgram& program, NodeRef ref, const LayoutMap& layout, FWContainer list, FWContainer product, FileWriter& out) {
   const IRNode& node = program[ref];

   if (layout.at(ref).kind == IRLayout::Kind::ChainList) {
      emitChainListTupleCount(program, chainBuild(program, layout, ref), list, product, node.legacyId, out);
      return;
   }
   if (node.children.empty()) {
      out << fw::fmt("{} *= {}.size();", product, list) << fw::endl();
      return;
   }

   auto sum = fw::fmt("sum{}", node.legacyId);
   auto size = fw::fmt("size{}", node.legacyId);
   auto iter = fw::fmt("iter{}", node.legacyId);

   out << fw::fmt("size_t {} = 0;", sum) << fw::endl()
       << fw::fmt("for (auto& {} : {}) {{", iter, list) << fw::endl()
       << fw::fmt("size_t {} = 1;", size) << fw::endl();

   // The child lists sit at the element slots the layout resolved.
   const auto& slots = layout.at(ref).slots;
   for (size_t i = 0; i != node.children.size(); ++i)
      emitNode(program, node.children[i], layout, fw::fmt("std::get<{}>({})", slots.children[i], iter), FWContainer(size), out);

   out << fw::fmt("{} += {};", sum, size) << fw::endl()
       << "}" << fw::endl()
       << fw::fmt("{} *= {};", product, sum) << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genSize(const IRProgram& program, TreeRef treeRef, const LayoutMap& layout, FileWriter& out) {
   const IRTree& tree = program[treeRef];

   out << "size_t size() const {" << fw::endl()
       << "size_t totalSize = 1;" << fw::endl();
   emitNode(program, tree.root, layout, "cl", "totalSize", out);
   out << "return totalSize;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
