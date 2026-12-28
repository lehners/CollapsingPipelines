#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/generator/fnode/ListTypes.hpp"
#include "factDB/newftree/generator/view/ViewListReferences.hpp"
#include "factDB/newftree/ir/Lower.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include <sstream>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::gen {
// ---------------------------------------------------------------------------------------------------
/// Renders the ListType block for `tree` with the visitor-based emitter and the IR-based one, and returns both.
/// Differences are expected and meant to be read, not to fail a check.
struct ListTypeComparison {
   std::string fromOld;
   std::string fromNew;
   bool identical = false;
};
// ---------------------------------------------------------------------------------------------------
inline ListTypeComparison compareListTypes(const FTree& tree) {
   ListTypeComparison result;
   const bool isView = tree.isComposedTree();

   {
      std::stringstream buffer;
      FileWriter writer(buffer);
      writer << fw::verbosity(false); // drop provenance comments: they name the emitter, so they always differ
      if (isView)
         ViewListReferences(writer, tree).gen(tree.getRootNode());
      else
         FNodeListTypes(writer, tree).gen(tree.getRootNode());
      result.fromOld = buffer.str();
   }
   {
      ir::IRProgram program;
      const ir::TreeRef ref = ir::lowerInto(program, tree);
      const ir::LayoutMap layout = ir::resolveLayout(program, ref, HTVMode::NONE);
      const ir::IRResolution res(program, HTVMode::NONE);

      std::stringstream buffer;
      FileWriter writer(buffer);
      writer << fw::verbosity(false);
      // differs for a view over a stored (pinned) value: the visitor-based emitter has no PinnedCursor
      genListTypes(program, ref, layout, res, writer);
      result.fromNew = buffer.str();
   }

   result.identical = result.fromOld == result.fromNew;
   return result;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::gen
// ---------------------------------------------------------------------------------------------------
