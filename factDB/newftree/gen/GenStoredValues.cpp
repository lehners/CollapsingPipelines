#include "factDB/newftree/gen/GenStoredValues.hpp"
#include "factDB/newftree/gen/GenListTypes.hpp"
#include "factDB/newftree/gen/GenNames.hpp"
#include "factDB/newftree/ir/IRChainQuery.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <optional>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
using namespace factDB::gen;
using namespace factDB::ir;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
const char* kindName(IRLayout::Kind kind) {
   switch (kind) {
      case IRLayout::Kind::OwnedList: return "OwnedList";
      case IRLayout::Kind::ViewCursor: return "ViewCursor";
      case IRLayout::Kind::ViewAlias: return "ViewAlias";
      case IRLayout::Kind::ChainList: return "ChainList";
      case IRLayout::Kind::NotEmitted: return "NotEmitted";
   }
   return "?";
}
// ---------------------------------------------------------------------------------------------------
std::logic_error unsupported(const IRProgram& program, NodeRef ref, const std::string& what) {
   return std::logic_error("codegen.reportTreeSizes: node " + std::to_string(program[ref].legacyId) + " of FactorizedTable" +
                           std::to_string(program[ref.owner()].legacyRootId) + " " + what);
}
// ---------------------------------------------------------------------------------------------------
// Per counted node, its slot in StoredValues::entries; null for walks that count no entries.
using EntrySlots = std::unordered_map<NodeRef, size_t>;
// Where a walk counts entries: `at` with `{}` for the slot (StoredValues' `v.entries[{}].second`, or an element's local
// array), and the counted nodes' slots.
struct EntryTarget {
   std::string at;
   const EntrySlots* slots;
   [[nodiscard]] std::string operator()(const std::string& slot) const {
      std::string out = at;
      out.replace(out.find("{}"), 2, slot);
      return out;
   }
   [[nodiscard]] std::string operator()(NodeRef ref) const { return (*this)(std::to_string(slots->at(ref))); }
};
// ---------------------------------------------------------------------------------------------------
// The build side a chain's entries point into: the Index node's iterator, whose position each entry stores, on a real
// tree rooted at the chain's counterpart.
IterRef chainBuild(const IRProgram& program, const IRResolution& res, NodeRef chain) {
   const IterRef build = program[chainIndexNode(program, res.layout(chain.owner()), chain)].indexIter;
   const IRTree& buildTree = program[build.owner()];
   if (buildTree.isComposed)
      throw unsupported(program, chain, "is a chain into the view FactorizedTable" + std::to_string(buildTree.legacyRootId));
   if (program.translate(chain, build.owner()) != buildTree.root)
      throw unsupported(program, chain, "is a chain to a non-root position of FactorizedTable" + std::to_string(buildTree.legacyRootId));
   return build;
}
// ---------------------------------------------------------------------------------------------------
void emitPositionValues(const IRProgram& program, const IRResolution& res, IterRef iter, FileWriter& out);
// ---------------------------------------------------------------------------------------------------
// The values one chain entry `entry` of `chain` stands for, as if copied: a scan row's values, else what the build
// iterator position it stores fixes (positionValues).
FWContainer entryValues(const IRProgram& program, const IRResolution& res, NodeRef chain, FWContainer entry) {
   const IterRef build = chainBuild(program, res, chain);
   const IRTree& buildTree = program[build.owner()];
   if (program[buildTree.root].isLeaf())
      return fw::fmt("{}", program[chain].ius.size());
   // the build tree emitted positionValues for `build` only if this walk succeeds; fail here with its reason
   std::stringstream dryRun;
   FileWriter discard(dryRun);
   emitPositionValues(program, res, build, discard);
   return fw::fmt("{}::positionValues{}({})", treeName(buildTree), program[build].legacyId, chainEntryIterator(program, build, std::move(entry)));
}
// ---------------------------------------------------------------------------------------------------
// The variables a walk adds a list's counts to: tuples, own values, shared values (own and shared may be one).
struct Sums {
   std::string tuples, own, shared;
};
// ---------------------------------------------------------------------------------------------------
// The whole list `list` of node `ref`, counting only elements that lead to a tuple: a bottom insert appends an entry
// per build row before the probe matches, and an unmatched one keeps an empty child list. Owned values add to
// `sums.own`, what chain entries stand for to `sums.shared`; `seq` makes the temporaries' names unique.
void emitList(const IRProgram& program, const IRResolution& res, NodeRef ref, FWContainer list, const Sums& sums, const EntryTarget* entries, size_t& seq, FileWriter& out) {
   const IRNode& node = program[ref];
   const IRLayout::Kind kind = res.layout(ref.owner()).at(ref).kind;
   const std::string n = std::to_string(seq++);
   switch (kind) {
      case IRLayout::Kind::OwnedList: {
         if (node.isLeaf()) { // every leaf entry is a tuple of its own
            if (entries)
               out << fw::fmt("{} += {}.size();", (*entries)(ref), list) << fw::endl();
            out << fw::fmt("{} += {}.size();", sums.tuples, list) << fw::endl()
                << fw::fmt("{} += {}.size() * {};", sums.own, list, node.ius.size()) << fw::endl();
            return;
         }
         const std::string element = "element" + n;
         out << fw::fmt("for (const auto& {} : {}) {{", element, list) << fw::endl();
         const auto& childSlots = res.layout(ref.owner()).at(ref).slots.children;
         // the element's entries below it count only if it leads to a tuple, so they collect locally first
         std::optional<EntryTarget> local;
         if (entries) {
            local = EntryTarget{"entries" + n + "[{}]", entries->slots};
            out << fw::fmt("std::array<size_t, {}> entries{}{{}};", entries->slots->size(), n) << fw::endl();
         }
         std::vector<Sums> children;
         for (size_t i = 0; i != node.children.size(); ++i) {
            const std::string c = n + "_" + std::to_string(i);
            children.push_back({"tuples" + c, "own" + c, "shared" + c});
            out << fw::fmt("size_t tuples{0} = 0, own{0} = 0, shared{0} = 0;", c) << fw::endl();
            emitList(program, res, node.children[i], fw::fmt("std::get<{}>({})", childSlots[i], element), children.back(), local ? &*local : nullptr, seq, out);
         }
         std::string tuples = "1", own = std::to_string(node.ius.size()), shared = "0";
         for (const Sums& c : children) {
            tuples += " * " + c.tuples;
            own += " + " + c.own;
            shared += " + " + c.shared;
         }
         out << fw::fmt("if (const size_t tuples{} = {}) {{", n, tuples) << fw::endl()
             << fw::fmt("{} += tuples{};", sums.tuples, n) << fw::endl()
             << fw::fmt("{} += {};", sums.own, own) << fw::endl()
             << fw::fmt("{} += {};", sums.shared, shared) << fw::endl();
         if (entries)
            out << fw::fmt("++{};", (*entries)(ref)) << fw::endl()
                << fw::fmt("for (size_t i = 0; i != entries{}.size(); ++i) {} += entries{}[i];", n, (*entries)("i"), n) << fw::endl();
         out << "}" << fw::endl()
             << "}" << fw::endl();
         return;
      }
      case IRLayout::Kind::ChainList: {
         const std::string entry = "chainEntry" + n;
         out << fw::fmt("for (const auto& {} : {})", entry, list) << fw::endl()
             << fw::fmt("if (const size_t tuples{} = {}) {{", n, chainEntryTuples(program, chainBuild(program, res, ref), fw::fmt("{}", entry))) << fw::endl()
             << fw::fmt("{} += tuples{};", sums.tuples, n) << fw::endl()
             << fw::fmt("{} += {};", sums.shared, entryValues(program, res, ref, fw::fmt("{}", entry))) << fw::endl();
         if (entries)
            out << fw::fmt("++{};", (*entries)(ref)) << fw::endl();
         out << "}" << fw::endl();
         return;
      }
      case IRLayout::Kind::ViewCursor:
      case IRLayout::Kind::ViewAlias:
      case IRLayout::Kind::NotEmitted:
         throw unsupported(program, ref, std::string("is a ") + kindName(kind) + ", which counting does not follow");
   }
}
// ---------------------------------------------------------------------------------------------------
// The values position `it` of `iter` stands for at the node `ref` it fixes: the node's IUs, then per child the child's
// position where `iter` fixes it too, else the child's whole list. A fixed chain node's children are those of the
// element its current entry points to.
void emitFixed(const IRProgram& program, const IRResolution& res, IterRef iter, NodeRef ref, const std::string& it, size_t& seq, FileWriter& out) {
   const IRNode& node = program[ref];
   const IRLayout::Kind kind = res.layout(ref.owner()).at(ref).kind;
   if (!program[iter].isRequired(ref))
      throw unsupported(program, ref, "is fixed by iterator " + std::to_string(program[iter].legacyId) + " without a cursor of its own");
   if (kind != IRLayout::Kind::OwnedList && kind != IRLayout::Kind::ChainList)
      throw unsupported(program, ref, std::string("is a fixed ") + kindName(kind));
   out << fw::fmt("values += {};", node.ius.size()) << fw::endl();

   const FWContainer position = fw::fmt("(*{}.get{}Ref())", it, iteratorVar(node));
   NodeRef elementNode = ref; // the node whose element holds the children's lists
   FWContainer element = fw::fmt("{}", position);
   if (kind == IRLayout::Kind::ChainList) {
      const IterRef build = chainBuild(program, res, ref);
      const IRTree& buildTree = program[build.owner()];
      if (program[buildTree.root].isLeaf())
         return; // a scan row has no children
      elementNode = buildTree.root;
      element = fw::fmt("(*{}.get{}Ref())", chainEntryIterator(program, build, fw::fmt("{}", position)), iteratorVar(program[elementNode]));
   }

   const auto& childSlots = res.layout(elementNode.owner()).at(elementNode).slots.children;
   for (size_t i = 0; i != program[elementNode].children.size(); ++i) {
      const NodeRef child = program[elementNode].children[i];
      const NodeRef inIterTree = elementNode == ref ? child : program.translate(child, iter.owner());
      if (fixedByBuild(program, iter, inIterTree))
         emitFixed(program, res, iter, inIterTree, it, seq, out);
      else
         emitList(program, res, child, fw::fmt("std::get<{}>({})", childSlots[i], element), {"tuples", "values", "values"}, nullptr, seq, out);
   }
}
// ---------------------------------------------------------------------------------------------------
// `template <typename It> static size_t positionValues<iter>(const It& it)`: what one position of `iter` stands for,
// as a chain entry storing it would be copied. A template, since the iterator struct is declared after it. Called only
// for an entry that leads to a tuple, so the fixed path counts in full; the whole lists below skip dangling elements.
void emitPositionValues(const IRProgram& program, const IRResolution& res, IterRef iter, FileWriter& out) {
   out << fw::fmt("template <typename It> static size_t positionValues{}(const It& it) {{", program[iter].legacyId) << fw::endl()
       << "size_t values = 0;" << fw::endl()
       << "[[maybe_unused]] size_t tuples = 0;" << fw::endl();
   size_t seq = 0;
   emitFixed(program, res, iter, program[iter.owner()].root, "it", seq, out);
   out << "return values;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
// The nodes storedValues() walks, in preorder: owned ones and chains, not what lies behind a chain.
void collectCounted(const IRProgram& program, const LayoutMap& layout, NodeRef ref, std::vector<NodeRef>& out) {
   const IRLayout::Kind kind = layout.at(ref).kind;
   if (kind != IRLayout::Kind::OwnedList && kind != IRLayout::Kind::ChainList)
      return;
   out.push_back(ref);
   if (kind == IRLayout::Kind::OwnedList)
      for (NodeRef child : program[ref].children)
         collectCounted(program, layout, child, out);
}
// ---------------------------------------------------------------------------------------------------
} // namespace
// ---------------------------------------------------------------------------------------------------
void factDB::gen::genStoredValues(const IRProgram& program, const IRResolution& res, TreeRef treeRef, FileWriter& out) {
   const IRTree& tree = program[treeRef];
   const LayoutMap& layout = res.layout(treeRef);
   if (layout.at(tree.root).kind != IRLayout::Kind::OwnedList)
      throw unsupported(program, tree.root, std::string("is the root but a ") + kindName(layout.at(tree.root).kind));

   size_t ius = 0;
   for (NodeRef ref : tree.preorder)
      ius += program[ref].ius.size();

   std::vector<NodeRef> counted;
   collectCounted(program, layout, tree.root, counted);
   EntrySlots slots;
   for (size_t i = 0; i != counted.size(); ++i)
      slots[counted[i]] = i;
   auto initial = fw::iter(counted | std::views::transform([&](NodeRef ref) { return fw::fmt("std::pair<size_t, size_t>{{{}, 0}}", program[ref].legacyId); }));

   out << fw::fmt("static constexpr size_t storedIUs = {};", ius) << fw::endl();
   // Which iterators later trees' chains store is not known yet: every iterator the walk supports gets one; a chain
   // storing another fails generation in entryValues with the reason.
   for (const IRIterator& iter : tree.iterators) {
      std::stringstream dryRun;
      FileWriter discard(dryRun);
      try {
         emitPositionValues(program, res, iter.self, discard);
      } catch (const std::logic_error&) {
         continue;
      }
      emitPositionValues(program, res, iter.self, out);
   }
   out << "struct StoredValues {" << fw::endl()
       << "size_t tuples = 0; ///< as counted by this walk; must equal size()" << fw::endl()
       << "size_t own = 0;" << fw::endl()
       << "size_t shared = 0;" << fw::endl()
       << "/// per counted node: {node id, entries}" << fw::endl()
       << fw::fmt("std::array<std::pair<size_t, size_t>, {}> entries = ", counted.size()) << "{" << initial << "};" << fw::endl()
       << "};" << fw::endl()
       << "StoredValues storedValues() const {" << fw::endl()
       << "StoredValues v;" << fw::endl();
   size_t seq = 0;
   const EntryTarget entries{"v.entries[{}].second", &slots};
   emitList(program, res, tree.root, "cl", {"v.tuples", "v.own", "v.shared"}, &entries, seq, out);
   out << "return v;" << fw::endl()
       << "}" << fw::endl();
}
// ---------------------------------------------------------------------------------------------------
