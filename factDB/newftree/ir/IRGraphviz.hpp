#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/ir/IRIteratorQuery.hpp"
#include "factDB/newftree/ir/IRProgram.hpp"
#include "factDB/queryc/NewFileWriter.hpp"
#include <ranges>
#include <stack>
#include <utility>
// ---------------------------------------------------------------------------------------------------
namespace factDB::ir {
// ---------------------------------------------------------------------------------------------------
/// Renders a lowered tree in exactly the format FNode::print produces, so the two can be diffed (Verify.hpp).
// ---------------------------------------------------------------------------------------------------
inline void printGraphvizNode(const IRProgram& program, NodeRef ref, NodeRef parent, FileWriter& out, bool printNodeId, const FWContainer& subgraphName) {
   const IRNode& node = program[ref];
   const auto nodeId = printNodeId ? node.legacyId : 0;

   out << fw::fmt("{3}_node{0} [label=\"{{{{{1} {0} }}|{{ {2} }}}}\"];", nodeId, toString(node.kind), fw::iter(node.ius), subgraphName) << fw::endl();
   if (parent.valid())
      out << fw::fmt("{0}_node{1} -> {0}_node{2};", subgraphName, printNodeId ? program[parent].legacyId : 0, nodeId) << fw::endl();

   for (NodeRef child : node.children)
      printGraphvizNode(program, child, ref, out, printNodeId, subgraphName);
}
// ---------------------------------------------------------------------------------------------------
inline void printGraphviz(const IRProgram& program, TreeRef treeRef, FileWriter& out, bool printNodeId = true, FWContainer subgraphName = fw::nop()) {
   if (subgraphName.isNOP()) {
      out << "digraph structs {" << fw::endl()
          << "node [shape=record];" << fw::endl();
   } else {
      out << fw::fmt("subgraph cluster_{} {{", subgraphName) << fw::endl()
          << fw::fmt("  style = \"{}\";", program[treeRef].isComposed ? "rounded,dashed" : "rounded") << fw::endl()
          << fw::fmt("  label = \"{}\";", subgraphName) << fw::endl()
          << fw::fmt("  anchor_{} [shape=point, width=0.01, style=invis];", subgraphName) << fw::endl();
   }
   printGraphvizNode(program, program[treeRef].root, NodeRef{}, out, printNodeId, subgraphName);
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
/// The generated struct's name, `FactorizedTable<root id>`, which is also its graphviz cluster's name.
inline FWContainer treeClassName(const IRProgram& program, TreeRef ref) {
   return fw::fmt("FactorizedTable{}", program[ref].legacyRootId);
}
// ---------------------------------------------------------------------------------------------------
/// Renders `rootRef` and every tree it was merged from: one cluster per tree plus one edge per merge input, as
/// FTree::printGeneration does except for the clusters' style, so a diff checks the lowered merge structure. A tree
/// reached along two merge paths is printed once per path.
inline void printComposition(const IRProgram& program, TreeRef rootRef, FileWriter& out) {
   std::stack<std::pair<TreeRef, TreeRef>> todos; // tree, and the tree that merged it (invalid for the root)
   todos.emplace(rootRef, TreeRef{});

   out << "digraph Trees {" << fw::endl()
       << "node [shape=record, fontsize=10];" << fw::endl()
       << fw::endl();

   while (!todos.empty()) {
      auto [ref, subsequent] = todos.top();
      todos.pop();

      const IRTree& tree = program[ref];
      if (tree.wasMerged) {
         todos.emplace(tree.topTree, ref);
         todos.emplace(tree.lowerTree, ref);
      }

      auto cn = treeClassName(program, ref);
      printGraphviz(program, ref, out, true, cn);

      if (subsequent.valid())
         out << fw::fmt("anchor_{0} -> anchor_{1} [ltail=cluster_{0}, lhead=cluster_{1}];", cn, treeClassName(program, subsequent)) << fw::endl();
   }

   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
/// printGraphvizNode's box plus one iterator's view of it: an IU starred if the iterator iterates it, a node dashed if
/// a referenced iterator fixes it, red if the iterator requires it.
inline void printIteratorGraphvizNode(const IRProgram& program, IterRef iter, NodeRef ref, NodeRef parent, FileWriter& out, const FWContainer& subgraphName) {
   const IRNode& node = program[ref];
   const OrderedIUSet& iteratedIUs = program[iter].iteratedIUs;
   auto markIU = [&](const IU* iu) { return iteratedIUs.contains(iu) ? fw::fmt("*{}*", iu) : fw::fmt("{}", iu); };

   out << fw::fmt("{3}_node{0} [label=\"{{{{{1} {0} }}|{{ {2} }}}}\"", node.legacyId, toString(node.kind),
                  fw::iter(node.ius | std::views::transform(markIU)), subgraphName)
       << fw::condition(isNodeRequiredByReferenceIterator(program, iter, ref), ", style=dashed")
       << fw::condition(program[iter].isRequired(ref), ", fontcolor=red")
       << "];" << fw::endl();
   if (parent.valid())
      out << fw::fmt("{0}_node{1} -> {0}_node{2};", subgraphName, program[parent].legacyId, node.legacyId) << fw::endl();

   for (NodeRef child : node.children)
      printIteratorGraphvizNode(program, iter, child, ref, out, subgraphName);
}
// ---------------------------------------------------------------------------------------------------
inline void printIteratorGraphviz(const IRProgram& program, IterRef iter, FileWriter& out, FWContainer subgraphName = fw::nop()) {
   if (subgraphName.isNOP()) {
      out << "digraph structs {" << fw::endl()
          << "node [shape=record];" << fw::endl();
   } else {
      out << fw::fmt("subgraph cluster_{} {{", subgraphName) << fw::endl()
          << "  style = rounded;" << fw::endl()
          << fw::fmt("  label = \"{}\";", subgraphName) << fw::endl()
          << fw::fmt("  anchor_{} [shape=point, width=0.01, style=invis];", subgraphName) << fw::endl();
   }
   printIteratorGraphvizNode(program, iter, program[iter.owner()].root, NodeRef{}, out, subgraphName);
   out << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::ir
// ---------------------------------------------------------------------------------------------------
