#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/generator/fnode/PushBack.hpp"
#include "factDB/newftree/generator/util/FIteratorGenerator.hpp"
#include <stack>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
struct DereferenceAllAccessible : public FIteratorGenerator {
   bool isRoot = true;
   const FIterator* composedIterator = nullptr;
   const FNode* parentNode = nullptr;

   DereferenceAllAccessible(FileWriter& o, const FIterator& iter) : FIteratorGenerator(o, iter) {};

   void visit(const FNodeOwning& node) override { visitAll(node); }
   // the index nodes must keep their type here: their attributes live in the iterator stored in the chain
   void visit(const FNodeIndex& node) override { visitAll(node); }
   void visit(const FNodeReferencing& node) override { visitAll(node); }
   void visit(const FNodeMerged& node) override { visitAll(node); }
   void visitAll(const FNode& node);
   void visitRoot(const FNodeMerged& node) override {
      isRoot = true;
      visitAll(node.getOwningNode());
   }
};
// ---------------------------------------------------------------------------------------------------
inline void DereferenceAllAccessible::visitAll(const FNode& node) {
   auto useHTV = getHTVModeSetting();

   if (!isRoot && !isNodeInIteratorContained(node))
      return;
   isRoot = false;
   if (useHTV == HTVMode::LAZY && (composedIterator != nullptr || node.getComposed() != nullptr)) {
      out << fw::fmt("template <{} Attribute> auto& get() const {{ return htv_{}.get<Attribute>(); }}", FTreePushBack::getPushbackEnum(node), FTreeUtil(node).iteratorVar()) << fw::endl();
   } else if (node.getIndexIterator() != nullptr) {
      out << fw::fmt("template <{} Attribute> auto& get() const {{ return std::get<1>({}).get<Attribute>(); }}", FTreePushBack::getPushbackEnum(node), FTreeUtil(node).elementOf(parentNode, fw::fmt("get{}()", FTreeUtil(node).iteratorVar()))) << fw::endl();
   } else {
      out << fw::pushSeparator("else ")
          << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(node)) << fw::endl();
      for (auto& iu : node.getIUs()) {
         // elementOf, not a bare *: below an index node get<iterN>() yields an Iterate<N> wrapping a chain
         // cursor, so the tuple holding the attributes is one dereference further in. The index branch
         // above and the child forwarding below already go through elementOf.
         out << fw::separator() << fw::fmt("if constexpr (Attribute == {}) return std::get<{}>({});", FTreePushBack::getPushbackEnumValue(node, *iu), FTreeUtil(node).getIUIdx(*iu), FTreeUtil(node).elementOf(parentNode, fw::fmt("get{}()", FTreeUtil(node).iteratorVar()))) << fw::endl();
      }
      out << "}" << fw::endl() << fw::popSeparator();
   }

   for (auto& child : node.getChildren()) {
      if (isNodeRequired(*child)) {
         TemporarySetter tsCI(composedIterator, composedIterator == nullptr ? node.getComposed() : composedIterator);
         TemporarySetter tsPN(parentNode, &node);
         apply(*child);
      } else if (useHTV == HTVMode::LAZY && (composedIterator != nullptr || node.getComposed() != nullptr)) {
         out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
             << fw::fmt("  return htv_{}.get<Attribute>();", FTreeUtil(node).iteratorVar()) << fw::endl()
             << fw::fmt("}}") << fw::endl();
      } else if (node.getIndexIterator() != nullptr) {
         // The child is not stored here, it hangs below the iterator kept in the chain entry -- and so does
         // everything below it, all fixed by that iterator, so the same forwarding reaches the whole subtree.
         auto element = FTreeUtil(node).elementOf(parentNode, FTreeUtil(node).iteratorVar());
         std::stack<const FNode*> todos;
         todos.emplace(child.get());
         while (!todos.empty()) {
            const FNode* cur = todos.top();
            todos.pop();
            out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*cur)) << fw::endl()
                << fw::fmt("  return std::get<1>({}).get<Attribute>();", FWContainer(element)) << fw::endl()
                << fw::fmt("}}") << fw::endl();
            for (auto& c : cur->getChildren())
               todos.emplace(c.get());
         }
      } else {
         out << fw::fmt("template <{} Attribute> auto& get() const {{", FTreePushBack::getPushbackEnum(*child)) << fw::endl()
             << fw::fmt("  return std::get<{}>(*{});", FTreeUtil(node).getChildIdx(*child), FTreeUtil(node).iteratorVar()) << fw::endl()
             << fw::fmt("}}") << fw::endl();
      }
   }
}
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------
