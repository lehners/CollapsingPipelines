#include "factDB/newftree/gen/GenSingleNodeTree.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "factDB/infra/iu.hpp"
#include "factDB/newftree/gen/DeclCheck.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/IRGraphviz.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <ranges>
#include <unordered_map>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
// The get<Attribute>() body: PBEnum<N> spans the table's full column list, but only the node's own columns get an
// if-constexpr arm; nothing asks for the others.
void emitDereference(const IRNode& node, const OrderedIUSet& tableIUs, FileWriter& out) {
   out << fw::pushSeparator("else ")
       << fw::fmt("template <{} Attribute> auto& get() const {{", pbEnum(node)) << fw::endl();
   for (size_t idx = 0; idx != tableIUs.size(); ++idx) {
      const IU* iu = tableIUs[idx];
      if (!node.ius.contains(*iu))
         continue;
      out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>(*get{}());", pbEnumMember(node, *iu), idx, iteratorVar(node)) << fw::endl();
   }
   out << "}" << fw::endl() << fw::popSeparator();
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genSingleNodeTree(const IRProgram& program, TreeRef treeRef, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const IRNode& node = program[tree.root];
   assert(tree.tableScan != nullptr);

   // Sized to the table's full column list (IRTree::tableScan).
   const OrderedIUSet tableIUs = tree.tableScan->collectIUs();
   std::unordered_map<const IU*, size_t, IUPointerHash, IUPointerEqual> tblIdx;
   for (size_t idx = 0; idx != tableIUs.size(); ++idx)
      tblIdx[tableIUs[idx]] = idx;

   auto types = fw::iter(tableIUs | std::views::transform([](const IU* iu) { return iu->type; }));
   // The graphviz comment, as for every other tree.
   out << fw::fmt("struct {} : public SingleNodeTree<{}> {{", treeName(tree), types) << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl();
   printGraphviz(program, treeRef, out);
   out << "*/" << fw::verbosity(true) << fw::endl()
       << fw::fmt("using SNT = SingleNodeTree<{}>;", types) << fw::endl()
       << fw::fmt("using {} = SNT::ListType;", listTypeName(node)) << fw::endl()
       << fw::endl()
       << fw::fmt("enum {} {{ {} }};", pbEnum(node), fw::iter(tableIUs)) << fw::endl();

   for (const IRIterator& iter : tree.iterators) {
      declcheck::declare(declcheck::Member::GetIterRef, tree.legacyRootId, iter.legacyId, node.legacyId);
      auto tblIdxIter = fw::iter(iter.iteratedIUs | std::views::transform([&](const IU* iu) { return tblIdx.at(iu); }));
      out << fw::fmt("struct {} : public Iterator<{}", iteratorName(iter), treeName(tree))
          << fw::condition(!iter.iteratedIUs.empty(), ", ") << tblIdxIter << "> {" << fw::endl()
          << "static const auto& fromTblIterator(const SNT::DefaultIterator& iter) {" << fw::endl()
          << fw::fmt("return reinterpret_cast<const {}&>(iter);", iteratorName(iter)) << fw::endl()
          << "}" << fw::endl()
          << fw::fmt("const auto* get{}() const {{ return elements; }}", iteratorVar(node)) << fw::endl()
          << fw::fmt("const auto& get{}Ref() const {{ return *elements; }}", iteratorVar(node)) << fw::endl()
          << fw::fmt("template <typename T> static {} fromReferencedIterator(const T& r) {{ return {{*r.elements}}; }}", iteratorName(iter)) << fw::endl();
      emitDereference(node, tableIUs, out);
      out << "};" << fw::endl()
          << fw::fmt("{0} begin{1}() {{ return {0}(*this); }}", iteratorName(iter), iter.legacyId) << fw::endl()
          << fw::endl();
   }
   out << "};" << fw::endl()
       << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
