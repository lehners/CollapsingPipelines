#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
void FNodeGenerator::apply(const factDB::FNode& node) {
   if (root) {
      root = false;
      switch (node.type) {
         case FNode::Reference: unreachable(); break; // visitRoot(static_cast<const FNodeReferencing&>(node)); break;
         case FNode::Owning: unreachable(); break; // visitRoot(static_cast<const FNodeOwning&>(node)); break;
         case FNode::Index: unreachable(); break; // visitRoot(static_cast<const FNodeOwning&>(node)); break;
         case FNode::Merged: visitRoot(static_cast<const FNodeMerged&>(node)); break;
      }
   } else {
      switch (node.type) {
         case FNode::Reference: visit(static_cast<const FNodeReferencing&>(node)); break;
         case FNode::Merged: visit(static_cast<const FNodeMerged&>(node)); break;
         case FNode::Owning: visit(static_cast<const FNodeOwning&>(node)); break;
         case FNode::Index: visit(static_cast<const FNodeIndex&>(node)); break;
      }
   }
}
// ---------------------------------------------------------------------------------------------------
void FNodeGenerator::recurseChildren(const factDB::FNode& node) {
   for (const std::unique_ptr<FNode>& child : node.getChildren()) {
      apply(*child);
   }
}
// ---------------------------------------------------------------------------------------------------
FileWriter& FNodeGenerator::gen(const FNode& node) {
   apply(node);
   return out;
}
// ---------------------------------------------------------------------------------------------------
