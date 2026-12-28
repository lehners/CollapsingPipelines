#include "factDB/algebra/visitors/factorized/FactorizedTreeDeriver.hpp"
#include "factDB/algebra/Count.hpp"
#include "factDB/algebra/InnerJoin.hpp"
#include "factDB/algebra/Print.hpp"
#include "factDB/algebra/Selection.hpp"
#include "factDB/algebra/TableScan.hpp"
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/Setting.hpp"
#include "factDB/infra/util/HTVMode.hpp"
#include "factDB/newftree/gen/CompareListTypes.hpp"
#include "factDB/newftree/generator/GenerateFTree.hpp"
#include "factDB/newftree/ir/Verify.hpp"
#include "factDB/newftree/ir/VerifyEnabled.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <cstdlib>
#include <iostream>
// ---------------------------------------------------------------------------------------------------
using namespace factDB::algebra::visitors;
// ---------------------------------------------------------------------------------------------------
static factDB::Setting<bool> factorizedPrint("codegen.factorized.print", false);
static factDB::Setting<bool> factorizedSize("codegen.factorized.size", false);
// ---------------------------------------------------------------------------------------------------
namespace {
/// Counts the trees the IR round-trip check (verifyIR) looked at, so "no mismatches" can be told apart from "never
/// ran". Prints once at exit, only when the check was enabled.
struct IRVerifyStats {
   size_t verified = 0;
   size_t failed = 0;
   ~IRVerifyStats() {
      if (verified != 0 || failed != 0)
         std::cout << "[ir.verify] trees checked: " << verified << ", mismatches: " << failed << std::endl;
   }
};
IRVerifyStats irVerifyStats;
/// The same for the merge structure between trees (ir::verifyComposition).
struct CompositionStats {
   size_t verified = 0;
   size_t failed = 0;
   ~CompositionStats() {
      if (verified != 0 || failed != 0)
         std::cout << "[ir.composition] roots checked: " << verified << ", mismatches: " << failed << std::endl;
   }
};
CompositionStats compositionStats;
/// The same for the comparison of the two ListType emitters (compareListTypes).
struct ListTypeStats {
   size_t compared = 0;
   size_t differing = 0;
   ~ListTypeStats() {
      if (compared != 0)
         std::cout << "[gen.listtypes] trees compared: " << compared << ", differing: " << differing << std::endl;
   }
};
ListTypeStats listTypeStats;
/// The same for the cursor-plan self-check (verifyCursors), reported as `[ir.cursors]`.
struct CursorStats {
   size_t verified = 0;
   size_t failed = 0;
   ~CursorStats() {
      if (verified != 0 || failed != 0)
         std::cout << "[ir.cursors] iterators checked: " << verified << ", failed: " << failed << std::endl;
   }
};
CursorStats cursorStats;
} // namespace
// ---------------------------------------------------------------------------------------------------
#ifdef NDEBUG
static factDB::Setting<bool> factorizedStatistics("codegen.factorized.statistics", false);
#else
static factDB::Setting<bool> factorizedStatistics("codegen.factorized.statistics", false);
#endif
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::visitPrepare(const Stage stage, const TableScan& tableScan) {
   if (stage == PrepareStage::BeforeCall) {
      assert(ftStorage.get(tableScan) == nullptr);

      FNodeOwning node;
      node.addIUs(tableScan.mustProduceTotal());
      FTree treeRaw = FTree::fromNodes(std::move(node));
      auto& tree = ownedTrees.emplace_back(std::move(treeRaw));
      tree.createIterator(tableScan.mustProduceFlat());
      tree.setTableScan(tableScan);
      tree.setComposedTree(false);

      ftStorage[tableScan] = &tree;
   } else {
      unreachable(); // no call in tablescan
   }
}
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::visitPrepare(const AlgebraVisitor::Stage stage, const InnerJoin& join) {
   if (stage == PrepareStage::BeforeCall) {
      composedStorage[join.getLeftChild()] = false;
      composedStorage[join.getRightChild()] = true;
   } else if (stage == PrepareStage::AfterCall) {
      // get the factorized tree from the child tree
      auto& leftInputFT = ftStorage[join.getLeftChild()];
      assert(leftInputFT != nullptr);
      assert(leftInputFT->getIterators().size() == 1);

      auto& rightTree = *ftStorage[join.getRightChild()];
      auto& afterTree = ownedTrees.emplace_back();

      FIterator& curIter = leftInputFT->getIteratorsNC().front();
      const Operator& leftOperator = FindPipelineBreaker::getPipelineStarter(*join.getLeftChild());
      const InnerJoin* leftJoin = InnerJoin::dynCast(&leftOperator);
      const FIterator* insertIterator = nullptr;

      // the left side and right should provide always all tuples already flat as we need them in the respective pipeline for the join
      switch (join.getJoinMode()) {
         case JoinMode::TopInsert:
            // The visitor-based generator's NONE mode fills the hashtable inside the left top insert's pipeline, which
            // only has that pipeline's flat tuples. So the merging iterator references an iterator over them, and the
            // merge copies the whole path down to those IUs. Every other mode fills the hashtable in a pass over the
            // finished tree (CodegenFactorized's append cache), and the merge references everything below the merging
            // iterator's nodes.
            if (getHTVModeSetting() == HTVMode::NONE && !SettingBase::getSetting<bool>("codegen.factorized.useIRGenerator")->get() && leftJoin != nullptr && leftJoin->getJoinMode() == JoinMode::TopInsert) {
               auto& childIter = leftInputFT->createIterator(leftJoin->getRightChild()->mustProduceFlat());
               curIter.setReferencedIterator(childIter);
            }
            insertIterator = &curIter;
            break;
         case JoinMode::BottomInsert:
            insertIterator = &curIter;
            break;
         default:
            unreachable();
      }
      assert(!leftInputFT->isComposedTree());
      auto& rightIter = rightTree.getIterators().front();
      {
         auto allowsParentComposedStorage = composedStorage[join];
         // add iterator, see above: only the flat subset required by the parent pipe needs to be flattened here,
         // everything else in getParentRequiredTotal() may stay nested and gets flattened later where it's actually consumed.
         afterTree.setComposedTree(join.getJoinMode() == JoinMode::TopInsert && allowsParentComposedStorage);

         FTree::mergeTrees(afterTree, *insertIterator, rightIter, join.getJoinMode());
         // the join's hashtable stores this iterator per entry, keyed by the join's left keys (CodegenFactorized's
         // getHashTableTranslator); a view or ChainList over that hashtable must name the same key type
         curIter.setHashKeyIUs(factDB::algebra::HashTableTranslator::getLeftKeys(join));

         afterTree.createIterator(join.mustProduceFlat());
         ftStorage[join] = &afterTree;
      }

      if (join.getJoinMode() == JoinMode::BottomInsert && (leftJoin != nullptr && leftJoin->getJoinMode() == JoinMode::TopInsert)) {
         // holds the iterator such that all merged nodes from the probe pipeline are fixed.
         // but for simplicity we can just fix the root node. This works, since only the root node is shared amongst different threads
         // all other nodes are not shared, hence, they stay the final nodes until the pipeline is iterated

         auto& parentIter = leftInputFT->createIterator(leftInputFT->getRootNode().getIUs());
         // now iterate through the necessary childs, this should be equivalent to iterating through all elements from the left subtree => but for convenience we use the iterator for all iterated ius
         curIter.setReferencedIterator(parentIter);
         assert(leftInputFT->getIterators().size() == 2);
      }
   }
}
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::visitPrepare(const AlgebraVisitor::Stage stage, const Count& count) {
   if (stage == PrepareStage::BeforeCall) {
      composedStorage[count] = true;
   } else {
      topmost_operator = &count;
      auto& fTree = *ftStorage[count];
      if (fTree.getIterators().empty())
         fTree.createIterator(fTree.getRootNode().getIUs());
   }
}
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::visitPrepare(const AlgebraVisitor::Stage stage, const Print& print) {
   if (stage == PrepareStage::BeforeCall) {
      composedStorage[print] = true;
   } else {
      topmost_operator = &print;
      auto& fTree = *ftStorage[print];
      auto lastIter = fTree.getIterators().back();
      auto newIter = fTree.createIterator(print.getRequiredIus());
      newIter.setReferencedIterator(lastIter);
   }
}
// ---------------------------------------------------------------------------------------------------
const factDB::FTree& FactorizedTreeDeriver::getFTree(const Operator& op) const {
   return *ftStorage.get(op);
}
// ---------------------------------------------------------------------------------------------------
struct GenerationHelper : public AlgebraVisitor {
   PipelineStore<factDB::FTree*>& ftStorage;
   /// What to do per tree; the walk is the same for both generators.
   const std::function<void(const factDB::FTree&)>& visit;
   /// Whether to run the IR self-checks below: genRootTrees does, forEachRootTree does not.
   bool checks;

   GenerationHelper(PipelineStore<factDB::FTree*>& ftStorage_, const std::function<void(const factDB::FTree&)>& visit_, bool checks_)
      : ftStorage(ftStorage_), visit(visit_), checks(checks_) {}

   /// Round-trip check of the IR lowering (newftree/ir): lowers `tree` and compares the result with it. Runs only if
   /// FACTDB_IR_VERIFY is set and prints only mismatches; generated output is unaffected.
   static void verifyIR(const factDB::FTree& tree) {
      if (!factDB::ir::verifyEnabled())
         return;
      std::string report;
      ++irVerifyStats.verified;
      if (!factDB::ir::verifyLowering(tree, &report)) {
         ++irVerifyStats.failed;
         std::cout << report << std::flush;
      }
   }

   /// The same round trip for the merge structure between trees: the composition rendered from the IR must equal
   /// FTree::printGeneration's.
   static void verifyComposition(const factDB::FTree& tree) {
      if (!factDB::ir::verifyEnabled())
         return;
      std::string report;
      ++compositionStats.verified;
      if (!factDB::ir::verifyComposition(tree, &report)) {
         ++compositionStats.failed;
         std::cout << report << std::flush;
      }
   }

   /// Runs verifyCursorPlan on every iterator of `tree`, if FACTDB_IR_VERIFY is set. NONE mode only. Skips single-node
   /// trees (no cursor plan) and view trees (resolved by resolveViewCursors, which verifyCursorPlan does not check).
   static void verifyCursors(const factDB::FTree& tree) {
      if (!factDB::ir::verifyEnabled() || factDB::getHTVModeSetting() != factDB::HTVMode::NONE)
         return;
      if (tree.getRootNode().getChildren().empty() || tree.isComposedTree())
         return;

      factDB::ir::IRProgram program;
      const factDB::ir::TreeRef ref = factDB::ir::lowerInto(program, tree);
      const factDB::ir::LayoutMap layout = factDB::ir::resolveLayout(program, ref, factDB::HTVMode::NONE);
      for (const factDB::ir::IRIterator& iter : program[ref].iterators) {
         std::string report;
         ++cursorStats.verified;
         if (!factDB::ir::verifyCursorPlan(program, iter.self, layout, &report)) {
            ++cursorStats.failed;
            std::cout << report << std::flush;
         }
      }
   }

   /// Prints the ListType blocks of the visitor-based and the IR-based generator for `tree` where they differ. Enabled
   /// by FACTDB_GEN_LISTTYPES, NONE mode only. A report, not a check: differences are expected.
   static void compareListTypes(const factDB::FTree& tree) {
      static const bool enabled = std::getenv("FACTDB_GEN_LISTTYPES") != nullptr;
      if (!enabled || factDB::getHTVModeSetting() != factDB::HTVMode::NONE)
         return;
      if (tree.getRootNode().getChildren().empty())
         return; // single-node trees have no ListType block (gen/GenSingleNodeTree.cpp)

      const auto comparison = factDB::gen::compareListTypes(tree);
      ++listTypeStats.compared;
      if (!comparison.identical) {
         ++listTypeStats.differing;
         std::cout << "=== ListType diff, FactorizedTable" << tree.getRootNode().getNodeId()
                   << (tree.isComposedTree() ? " (view)" : " (real)") << "\n--- old ---\n"
                   << comparison.fromOld << "--- new ---\n"
                   << comparison.fromNew << std::flush;
      }
   }

   void visitProduce(const factDB::algebra::InnerJoin& join) override {
      const factDB::FTree* fTree = ftStorage[join];
      if (checks) {
         verifyIR(*fTree);
         verifyComposition(*fTree);
         verifyCursors(*fTree);
         compareListTypes(*fTree);
      }
      visit(*fTree);
      join.getRightChild()->produce(*this);
   }
   void visitProduce(const factDB::algebra::CrossProduct&) override { __builtin_unreachable(); }
   void visitProduce(const factDB::algebra::Print& op) override { op.getChild()->produce(*this); }
   void visitProduce(const factDB::algebra::Selection& op) override { op.getChild()->produce(*this); }
   void visitProduce(const factDB::algebra::TableScan& op) override {
      if (checks) {
         verifyIR(*ftStorage[op]);
         verifyComposition(*ftStorage[op]);
         verifyCursors(*ftStorage[op]);
         compareListTypes(*ftStorage[op]);
      }
      visit(*ftStorage[op]);
   }
   void visitProduce(const factDB::algebra::Count& op) override { op.getChild()->produce(*this); }
};
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::genRootTrees(fw::FileWriter& out, const TreeEmitter& emit) {
   // we have to derive the rightmost tree since we may lose some trees there
   assert(topmost_operator != nullptr);

   const std::function<void(const factDB::FTree&)> visit = [&](const factDB::FTree& tree) { emit(tree, out); };
   GenerationHelper gh{ftStorage, visit, true};
   topmost_operator->produce(gh);
}
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::forEachRootTree(const std::function<void(const factDB::FTree&)>& visit) {
   assert(topmost_operator != nullptr);
   GenerationHelper gh{ftStorage, visit, false};
   topmost_operator->produce(gh);
}
// ---------------------------------------------------------------------------------------------------
void FactorizedTreeDeriver::genRootTrees(fw::FileWriter& out) {
   std::unordered_set<const factDB::FTree*> generated;
   genRootTrees(out, [&generated](const factDB::FTree& tree, fw::FileWriter& stream) {
      factDB::GenerateFTree::genStruct(tree, stream, generated);
   });
}
// ---------------------------------------------------------------------------------------------------
