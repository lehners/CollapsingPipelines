#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FTree.hpp"
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct GenerateFTree {
   static std::vector<FWContainer> getRequiredHeaders();
   static void genStruct(const FTree& tree, fw::FileWriter& out, std::unordered_set<const FTree*>& generatedTrees);

   static void genSingleNodeTree(const FTree& tree, fw::FileWriter& out);
   static void genFTree(const FTree& tree, fw::FileWriter& out);
   static void genView(const FTree& tree, fw::FileWriter& out);

   static void genViewIterator(const FIterator& iterator, fw::FileWriter& out);
   static void genHashtableView(const FIterator& iterator, fw::FileWriter& out);
   static void genIterator(const FIterator& iterator, fw::FileWriter& out, std::unordered_set<size_t>& generatedIterators);
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------