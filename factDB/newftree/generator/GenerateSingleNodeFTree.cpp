#include "factDB/algebra/TableScan.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/fnode/Graphviz.hpp"
#include "factDB/newftree/generator/iterator/DereferenceAllAccessibleTableScan.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genSingleNodeTree(const FTree& tree, fw::FileWriter& out) {
   auto& rootNode = tree.getRootNode();
   FTreeTranslator trans(tree);
   auto tmp = SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->setTemporary(false);
   assert(tree.getTableScan() != nullptr);
   auto ius = tree.getTableScan()->collectIUs();
   std::unordered_map<const IU*, size_t, IUPointerHash, IUPointerEqual> iu2tblIdx;
   for (size_t idx = 0; idx != ius.size(); ++idx)
      iu2tblIdx[ius[idx]] = idx;

   auto typeIter = fw::iter(ius | std::views::transform([](const IU* iu) { return iu->type; }));
   out << fw::fmt("struct {} : public SingleNodeTree<{}> {{", trans.classname(), typeIter) << fw::endl()
       << fw::fmt("  using SNT = SingleNodeTree<{}>;", typeIter) << fw::endl()
       << fw::fmt("  using {} = SNT::ListType;", FTreeUtil(rootNode).listType()) << fw::endl()
       << fw::endl()
       << fw::fmt("  enum {} {{ {} }};", FTreePushBack::getPushbackEnum(rootNode), fw::iter(ius)) << fw::endl();

   for (auto& iter : tree.getIterators()) {
      auto tblIdxIter = fw::iter(iter.getIteratedIUs() | std::views::transform([&](const IU* iu) { return iu2tblIdx[iu]; }));
      out << fw::fmt("struct {} : public Iterator<{}", FTreeUtil::getIteratorName(iter), trans.classname()) << fw::condition(!iter.getIteratedIUs().empty(), ", ") << tblIdxIter << fw::fmt("> {{") << fw::endl()
          << fw::fmt("static const auto& fromTblIterator(const SNT::DefaultIterator& iter) {{") << fw::endl()
          << fw::fmt("  return reinterpret_cast<const {}&>(iter);", FTreeUtil::getIteratorName(iter)) << fw::endl()
          << fw::fmt("}}") << fw::endl()
          << fw::fmt("  const auto* get{}() const {{ return elements; }}", FTreeUtil(rootNode).iteratorVar()) << fw::endl()
          << fw::fmt("  const auto& get{}Ref() const {{ return *elements; }}", FTreeUtil(rootNode).iteratorVar()) << fw::endl()
          << fw::fmt("  template <typename T> static {} fromReferencedIterator(const T& r) {{ return {{*r.elements}}; }}", FTreeUtil::getIteratorName(iter)) << fw::endl();
      DereferenceAllAccessibleTableScan(out, iter).gen() << fw::endl()
                                                         << fw::fmt("}};") << fw::endl()
                                                         << fw::fmt("{0} begin{1}() {{ return {0}(*this); }}", FTreeUtil::getIteratorName(iter), iter.getIteratorID()) << fw::endl()
                                                         << fw::endl();
   }
   out << "};" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------