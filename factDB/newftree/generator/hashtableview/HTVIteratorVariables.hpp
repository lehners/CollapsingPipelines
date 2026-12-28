#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVIteratorVariables : public FIteratorGenerator {
   HTVIteratorVariables(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {}

   void visit(const FNodeOwning& node) override {
      assert(iterator.getRequiredNodeIDs().contains(node.getNodeId()));
      out << fw::fmt("Iterate{} {};", node.getNodeId(), FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("auto& get{0}() {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl()
          << fw::fmt("auto get{0}() const {{ return {0}; }}", FTreeUtil(node).iteratorVar()) << fw::endl();
      recurseRequiredChildren(node);
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
