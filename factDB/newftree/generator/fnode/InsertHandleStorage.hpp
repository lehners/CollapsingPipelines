#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/util/FNodeGenerator.hpp"
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct InsertHandleStorage : public FNodeGenerator {
   const FTree& currentTree;
   IUSet previousIUs;

   InsertHandleStorage(FileWriter& o, const FTree& mergedFTree)
      : FNodeGenerator(o), currentTree(mergedFTree) {}

   void visitRoot(const FNodeMerged&) override;
   void visit(const FNodeOwning&) override { unreachable(); }
   void visit(const FNodeMerged&) override;
   void visit(const FNodeIndex&) override;
   void visit(const FNodeReferencing&) override;
};
// ---------------------------------------------------------------------------------------------------
// Since the handle is only owned by us and nobody can access it, it should be safe to use single-threaded containers.
inline void InsertHandleStorage::visitRoot(const FNodeMerged& /*outputRoot*/) {
   out << "struct InsertHandleStorage {" << fw::endl();
   apply(*currentTree.getInsertedNode());
   out << "};" << fw::endl()
       << "static InsertHandleStorage createHandleStorage() { return {};}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
inline void InsertHandleStorage::visit(const FNodeMerged& node) {
   IUSet currentIUs = previousIUs;
   auto collectedNodes = node.getCollectedNodes();
   for (auto& n : collectedNodes)
      currentIUs.insert(n->getIUs().front());

   auto iuIter = fw::iter(currentIUs | std::views::transform([](const IU* iu) { return fw::fmt("const {}*", iu->type); }));
   out << fw::fmt("std::unordered_map<std::tuple<{}>, {}::{}::Iterator, HashTuple> handle{}map;", iuIter, FTreeTranslator(currentTree).classname(), FTreeUtil(node).listType(), node.getNodeId()) << fw::endl();
   TemporarySetter ts(previousIUs, currentIUs);
   recurseChildren(node);
}
// ---------------------------------------------------------------------------------------------------
inline void InsertHandleStorage::visit(const FNodeReferencing& /*node*/) {
   // reference nodes are not cached.
}
// ---------------------------------------------------------------------------------------------------
inline void InsertHandleStorage::visit(const FNodeIndex&) {
   // index nodes are not cached
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
