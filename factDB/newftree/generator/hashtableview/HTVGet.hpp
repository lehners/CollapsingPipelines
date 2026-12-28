#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <cassert>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct HTVGet : public FIteratorGenerator {
   FTreeTranslator upper;
   FTreeTranslator lower;

   IUSet upperIUs;
   std::unordered_set<size_t> availableNodes;
   std::unordered_set<size_t> availableNodesUpper;

   HTVGet(FileWriter& o, const FIterator& iter)
      : FIteratorGenerator(o, iter),
        upper(*iter.getOwner().getTopTree(), "upper"),
        lower(*iter.getOwner().getLowerTree(), "lower"),
        upperIUs(upper.getFTree().collectIUs()),
        availableNodes(iterator.getOwner().collectComposedAvailableNodes(FTree::IgnoreLowerRoots)),
        availableNodesUpper(iterator.getOwner().collectComposedAvailableNodes(FTree::OnlyUpper)) {
   }

   void visit(const FNodeOwning& node) override;
};
// ---------------------------------------------------------------------------------------------------
inline void HTVGet::visit(const FNodeOwning& node) {
   //if (!isNodeRequired(node))
   //   return;
   out << fw::pushSeparator("else ")
       << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl();
   bool isUpperTree = upperIUs.contains(node.getIUs().front());
   if (isUpperTree && availableNodesUpper.contains(node.getNodeId())) {
      for (const auto* iu : node.getIUs()) {
         assert(upperIUs.contains(iu));
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return {}.get<{}::{}>();", FTreePushBack::getPushbackEnumValue(node, *iu), upper.name(), upper.classname(), iu) << fw::endl();
      }
   } else if (isUpperTree && iterator.getRequiredNodeIDs().contains(node.getNodeId())) {
      for (const auto* iu : node.getIUs()) {
         assert(upperIUs.contains(iu));
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return {}.get<{}::{}>();", FTreePushBack::getPushbackEnumValue(node, *iu), FTreeUtil(node).iteratorVar(), upper.classname(), iu) << fw::endl();
      }
   } else if (isUpperTree) {
      out << "// for upper not generated " << node.getIUs().front() << fw::endl();
   } else if (!isUpperTree && availableNodes.contains(node.getNodeId()) && node.isRequired(iterator)) {
      out << fw::fmt("return {}.get<Attribute>();", FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (!isUpperTree && availableNodes.contains(node.getNodeId())) {
      // out << fw::fmt("return get{}().get<Attribute>();", FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (isNodeRequired(node)) {
      // a new getter has to be generated since we are the first to iterate over this node
      out << fw::fmt("return {}.get<Attribute>();", FTreeUtil(node).iteratorVar()) << fw::endl();
   }
   out << "}" << fw::endl() << fw::popSeparator();

   for (auto& child : node.getChildren()) {
      if (availableNodes.contains(child->getNodeId()) || isNodeRequired(*child)) {
         apply(*child);
      } else if (availableNodes.contains(node.getNodeId())) {
         const IU* iu = child->getIUs().front();
         if (upperIUs.contains(iu)) {
            out << fw::fmt("template <{} Attribute> auto& get() const {{ return upper.get<Attribute>(); }}", FTreePushBack::getPushbackEnum(*child)) << fw::endl();
         } else {
            out << fw::fmt("// template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
                << fw::fmt("//   return lower.get<Attribute>();") << fw::endl()
                << fw::fmt("// }}") << fw::endl();
         }
      } else {
         out << fw::fmt("template <{} Attribute> auto& get() const {{ return {}.get<Attribute>(); }}", FTreePushBack::getPushbackEnum(*child), FTreeUtil(node).iteratorVar()) << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
