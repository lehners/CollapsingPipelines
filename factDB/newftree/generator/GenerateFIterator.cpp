// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/generator/iterator/Begin.hpp"
#include "factDB/newftree/generator/iterator/BeginAt.hpp"
#include "factDB/newftree/generator/iterator/ClearCachedIteratedTupleSize.hpp"
#include "factDB/newftree/generator/iterator/Constructor.hpp"
#include "factDB/newftree/generator/iterator/Dereference.hpp"
#include "factDB/newftree/generator/iterator/DereferenceAllAccessible.hpp"
#include "factDB/newftree/generator/iterator/DereferenceAllAccessibleTableScan.hpp"
#include "factDB/newftree/generator/iterator/End.hpp"
#include "factDB/newftree/generator/iterator/Equality.hpp"
#include "factDB/newftree/generator/iterator/FromHandleStorage.hpp"
#include "factDB/newftree/generator/iterator/FromReferenceIter.hpp"
#include "factDB/newftree/generator/iterator/GetIteratorVariable.hpp"
#include "factDB/newftree/generator/iterator/Increment.hpp"
#include "factDB/newftree/generator/iterator/IsLast.hpp"
#include "factDB/newftree/generator/iterator/IsOtherRoot.hpp"
#include "factDB/newftree/generator/iterator/IsSubtreeEmpty.hpp"
#include "factDB/newftree/generator/iterator/IterableSize.hpp"
#include "factDB/newftree/generator/iterator/IterateNode.hpp"
#include "factDB/newftree/generator/iterator/IteratedTupleSize.hpp"
#include "factDB/newftree/generator/iterator/IteratorGraphviz.hpp"
#include "factDB/newftree/generator/iterator/IteratorVars.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void GenerateFTree::genIterator(const factDB::FIterator& iter, fw::FileWriter& out, std::unordered_set<size_t>& generatedIterators) {
   if (iter.hasReferencedIterator())
      genIterator(iter.getReferencedIterator(), out, generatedIterators);

   if (generatedIterators.contains(iter.getIteratorID()))
      return; // already generated early
   generatedIterators.insert(iter.getIteratorID());

   out << fw::fmt("struct {} {{", FTreeUtil::getIteratorName(iter)) << fw::endl();
   if (iter.hasReferencedIterator())
      out << fw::fmt("// referenced iterator: {}", FTreeUtil::getIteratorName(iter.getReferencedIterator())) << fw::endl();

   auto genTypes = [](const factDB::OrderedIUSet& ius) {
      return fw::iter(ius | std::views::transform([](const IU* iu) {
                         return fw::lc("const ", iu->type.toString());
                      }));
   };
   out << "// iterated IUs: " << fw::pushSeparator(", ") << fw::iter(iter.getIteratedIUs()) << fw::popSeparator() << fw::endl()
       << "/*" << fw::verbosity(false) << fw::endl()
       << IteratorGraphviz(out, iter) << "*/" << fw::verbosity(true) << fw::endl()
       << "public:" << fw::endl()
       << "  // using difference_type   = std::ptrdiff_t;" << fw::endl()
       << "  // using iterator_category = std::forward_iterator_tag;" << fw::endl()
       << "  // using pointer           = void;" << fw::endl()
       << fw::fmt("using reference = std::tuple<{}>;", genTypes(iter.getIteratedIUs())) << fw::endl()
       << fw::endl();
   IteratorVars(out, iter).gen() << fw::endl()
                                 << fw::endl()
                                 << fw::fmt("{}() = default;", FTreeUtil::getIteratorName(iter)) << fw::endl();
   Constructor(out, iter).gen() << fw::endl();
   FromReferencedIterator(out, iter).gen() << fw::endl();
   FromHandleStorage(out, iter).gen() << fw::endl();
   GetIteratorVariable(out, iter).gen() << fw::endl();
   Begin(out, iter).gen() << fw::endl();
   BeginAt(out, iter).gen() << fw::endl();
   if (false)
      End(out, iter).gen() << fw::endl();
   IsLast(out, iter).gen() << fw::endl();
   IsSubtreeEmpty(out, iter).gen() << fw::endl();
   IsOtherRoot(out, iter).gen() << fw::endl();
   IterableSize(out, iter).gen() << fw::endl();
   ClearCachedIteratedTupleSize(out, iter).gen() << fw::endl();
   IteratedTupleSize(out, iter).gen() << fw::endl();
   Equality(out, iter).gen() << fw::endl();
   Increment(out, iter).gen() << fw::endl();
   DereferenceAllAccessible(out, iter).gen() << fw::endl();
   Dereference(out, iter).gen() << fw::endl();
   IterateNode(out, iter).gen() << fw::endl()
                                << "};" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
