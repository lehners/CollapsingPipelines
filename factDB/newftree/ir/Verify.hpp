#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/ir/IRCursor.hpp"
#include "factDB/newftree/ir/IRGraphviz.hpp"
#include "factDB/newftree/ir/Lower.hpp"
#include "factDB/newftree/ir/ResolveCursors.hpp"
#include "factDB/newftree/ir/ResolveLayout.hpp"
#include <sstream>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Round-trip check: the IR of `tree` rendered as graphviz must equal FNode::print of the FTree (both without
/// provenance comments).
inline bool verifyLowering(const FTree& tree, std::string* report = nullptr) {
   std::stringstream fromFTree;
   {
      FileWriter writer(fromFTree);
      writer << fw::verbosity(false);
      tree.getRootNode().print(writer);
   }

   IRProgram program;
   const TreeRef ref = lowerInto(program, tree);

   std::stringstream fromIR;
   {
      FileWriter writer(fromIR);
      writer << fw::verbosity(false);
      printGraphviz(program, ref, writer);
   }

   const bool equal = fromFTree.str() == fromIR.str();
   const auto& diag = program.diagnostics;
   const bool clean = diag.clean();

   if (report != nullptr && (!equal || !clean)) {
      std::stringstream out;
      out << "IR lowering mismatch for FactorizedTable" << tree.getRootNode().getNodeId() << "\n";
      if (!equal)
         out << "--- from FTree ---\n"
             << fromFTree.str() << "--- from IR ---\n"
             << fromIR.str();
      if (!clean)
         out << "diagnostics: unresolvedCollectedNodes=" << diag.unresolvedCollectedNodes
             << " unresolvedIterators=" << diag.unresolvedIterators
             << " unresolvedRequiredNodes=" << diag.unresolvedRequiredNodes << "\n";
      *report = out.str();
   }
   return equal && clean;
}
// ---------------------------------------------------------------------------------------------------
/// Drops whole-line `style = ...;` subgraph attributes: printComposition marks composed trees dashed, the FTree
/// renderer does not, and the comparison is about structure, not cosmetics.
inline std::string stripStyleAttribute(const std::string& dot) {
   std::stringstream in(dot), out;
   for (std::string line; std::getline(in, line);) {
      const size_t begin = line.find_first_not_of(" \t");
      if (begin != std::string::npos && line.size() - begin >= 5 && line.compare(begin, 5, "style") == 0) {
         const size_t eq = line.find_first_not_of(" \t", begin + 5);
         if (eq != std::string::npos && line[eq] == '=' && line.back() == ';')
            continue;
      }
      out << line << '\n';
   }
   return out.str();
}
// ---------------------------------------------------------------------------------------------------
/// The round trip one level up: printComposition of the lowered program against FTree::printGeneration -- the merge
/// structure between trees, which verifyLowering does not see.
inline bool verifyComposition(const FTree& tree, std::string* report = nullptr) {
   std::stringstream fromFTree;
   {
      FileWriter writer(fromFTree);
      writer << fw::verbosity(false);
      tree.printGeneration(writer);
   }

   IRProgram program;
   const TreeRef ref = lowerInto(program, tree);

   std::stringstream fromIR;
   {
      FileWriter writer(fromIR);
      writer << fw::verbosity(false);
      printComposition(program, ref, writer);
   }

   // Compared with the style attribute normalized away -- see stripStyleAttribute. The report prints the
   // normalized dumps too, so what it shows is what actually failed.
   const std::string fromFTreeDot = stripStyleAttribute(fromFTree.str());
   const std::string fromIRDot = stripStyleAttribute(fromIR.str());
   if (fromFTreeDot == fromIRDot)
      return true;

   if (report != nullptr) {
      std::stringstream out;
      out << "IR composition mismatch for FactorizedTable" << tree.getRootNode().getNodeId() << "\n"
          << "--- from FTree ---\n"
          << fromFTreeDot << "--- from IR ---\n"
          << fromIRDot;
      *report = out.str();
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
/// Checks resolveCursors' output against the requirements it encodes: Fixed iff directly required, Delegated with a
/// valid delegate that requires the node, steps/ownsAttributes matching the shape. Real (NONE) trees only.
inline bool verifyCursorPlan(const IRProgram& program, IterRef iterRef, const LayoutMap& layout, std::string* report = nullptr) {
   const IRTree& tree = program[iterRef.owner()];
   if (tree.isComposed)
      return true; // view trees are resolved by resolveViewCursors

   const IRCursorPlan plan = resolveCursors(program, iterRef, layout, HTVMode::NONE);
   const IRIterator& iter = program[iterRef];

   bool ok = true;
   std::stringstream out;
   for (const IRCursor& c : plan.cursors) {
      if (iter.isRequired(c.node) && c.shape != CursorShape::Fixed) {
         ok = false;
         out << "node " << c.node.idx << ": iterator directly requires it but shape != Fixed\n";
      }
      if (c.shape == CursorShape::Fixed && c.steps) {
         ok = false;
         out << "node " << c.node.idx << ": Fixed but steps == true\n";
      }
      if (c.shape == CursorShape::List && !c.steps) {
         ok = false;
         out << "node " << c.node.idx << ": List but steps == false\n";
      }
      if (c.shape == CursorShape::Ref) {
         if (!c.delegate.valid() || !c.delegateNode.valid()) {
            ok = false;
            out << "node " << c.node.idx << ": Ref but delegate/delegateNode invalid\n";
         } else if (!program[c.delegate].isRequired(c.delegateNode)) {
            ok = false;
            out << "node " << c.node.idx << ": delegate iterator does not actually require delegateNode\n";
         }
      }
      if (c.shape != CursorShape::List && c.ownsAttributes) {
         ok = false;
         out << "node " << c.node.idx << ": non-List shape but ownsAttributes == true\n";
      }
   }

   if (!ok && report != nullptr) {
      std::stringstream header;
      header << "IRCursorPlan self-check failed for iterator " << iter.legacyId << " of FactorizedTable"
             << tree.legacyRootId << "\n"
             << out.str();
      *report = header.str();
   }
   return ok;
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
