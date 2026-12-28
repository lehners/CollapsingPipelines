#include "factDB/newftree/generator/util/FGenUtil.hpp"
#include "factDB/algebra/translator/ChainingHashtableTranslator.hpp"
#include "factDB/infra/util/HTVMode.hpp"
// ---------------------------------------------------------------------------------------------------
using namespace factDB;
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
static size_t handleID = 0;
// ---------------------------------------------------------------------------------------------------
FWContainer push_back_helper(FTreeTranslator& translator, const FNode* owner, const FHandle& parentHandle, FHandle& childHandle, const IU& pivot, FWContainer&& iterator, const FWContainer& tlsLocal) {
   childHandle.setUniqueID();

   auto resultContainer = childHandle.isEmpty() ? fw::nop() : fw::fmt("auto {} = ", childHandle.gen());
   [[maybe_unused]] auto useTLS = SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get();

   if (owner == &translator.tree_.getRootNode()) {
      if (tlsLocal.isNOP()) {
         assert(!useTLS);
         return fw::fmt("{}{}.push_back({}, {});", std::move(resultContainer), translator.name(), translator.iuEnum(pivot), std::move(iterator));
      } else {
         assert(useTLS);
         return fw::fmt("{}{}.push_back({}, {}, {});", std::move(resultContainer), translator.name(), translator.iuEnum(pivot), std::move(iterator), tlsLocal);
      }
   } else {
      assert(tlsLocal.isNOP());
      return fw::fmt("{}{}.push_back(*{}, {}, {});", std::move(resultContainer), translator.name(), parentHandle.gen(), translator.iuEnum(pivot), std::move(iterator));
   }
}
// ---------------------------------------------------------------------------------------------------
} // anonymous namespace
// ---------------------------------------------------------------------------------------------------
void FHandle::setUniqueID() {
   id = handleID++;
}
// ---------------------------------------------------------------------------------------------------
void FHandle::resetCounters() {
   handleID = 0;
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::genParamList() {
   return fw::iter(node.getIUs() | std::views::transform([](const IU* iu) {
                      return fw::fmt("const {}& {}", iu->type.toString(), iu);
                   }));
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::genTypes(bool references) {
   return fw::iter(node.getIUs() | std::views::transform([references](const IU* iu) {
                      return fw::lc(iu->type.toString(), fw::condition(references, "&"));
                   }));
}
// ---------------------------------------------------------------------------------------------------
size_t FTreeUtil::getSizeIdx() {
   assert(SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get());
   return 0;
}
// ---------------------------------------------------------------------------------------------------
size_t FTreeUtil::getIUIdx(const factDB::IU& iu) const {
   auto it = std::find(node.getIUs().begin(), node.getIUs().end(), &iu);
   assert(it != node.getIUs().end());

   size_t ret = std::distance(node.getIUs().begin(), it);
   ret += SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get();
   ret += SettingBase::getSetting<bool>("codegen.factorized.iusFirst")->get() ? 0 : node.getChildren().size();
   return ret;
}
// ---------------------------------------------------------------------------------------------------
size_t FTreeUtil::getChildIdx(const factDB::FNode& child) const {
   auto it = std::find_if(node.getChildren().begin(), node.getChildren().end(), [&](const auto& cur) { return cur.get() == &child; });
   assert(it != node.getChildren().end());

   auto fSizePerList = SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get();
   auto iuOffset = SettingBase::getSetting<bool>("codegen.factorized.iusFirst")->get() ? node.getIUs().size() : 0;

   return std::distance(node.getChildren().begin(), it) + fSizePerList + iuOffset;
}
// ---------------------------------------------------------------------------------------------------
size_t FTreeUtil::getChildIdx(size_t childIdx) const {
   auto fSizePerList = SettingBase::getSetting<bool>("codegen.factorized.sizePerList")->get();
   auto iuOffset = SettingBase::getSetting<bool>("codegen.factorized.iusFirst")->get() ? node.getIUs().size() : 0;
   return childIdx + fSizePerList + iuOffset;
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::childList(const FTree& tree, const factDB::FNode& child, FWContainer parentExpr) const {
   if (node.getIndexIterator() != nullptr) {
      assert(!child.getIUs().empty());
      return fw::fmt("std::get<1>({}).get<{}>()", std::move(parentExpr), FTreeTranslator(tree).iuEnum(*child.getIUs().front()));
   }
   return fw::get(getChildIdx(child), std::move(parentExpr));
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::childCursor(const FTree& tree, const factDB::FNode& child, FWContainer parentExpr) const {
   return FTreeUtil(child).beginFrom(&node, childList(tree, child, std::move(parentExpr)));
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::beginFrom(const factDB::FNode* parent, FWContainer listExpr) const {
   if (parent == nullptr || parent->getIndexIterator() == nullptr)
      return fw::fmt("{}.begin()", std::move(listExpr));
   return fw::fmt("{}::Iterator({}.begin())", listType(), std::move(listExpr));
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::elementOf(const factDB::FNode* parent, FWContainer iterExpr) const {
   if (parent == nullptr || parent->getIndexIterator() == nullptr)
      return fw::fmt("*{}", std::move(iterExpr));
   return fw::fmt("**{}", std::move(iterExpr));
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::getQualifiedIteratorName(const FIterator& iterator) {
   return fw::fmt("{}::FactorizedIterator{}", FTreeTranslator(iterator.getOwner()).classname(), iterator.getIteratorID());
}
// ---------------------------------------------------------------------------------------------------
namespace {
// The current query's slot-holding build iterators (new generator); replaced by every query's CodegenFactorized::open.
std::unordered_set<const FIterator*> sizeSlotBuilds;
} // namespace
bool FTreeUtil::hashtableValueHasSizeSlot(const FIterator& build) {
   if (SettingBase::getSetting<bool>("codegen.factorized.useIRGenerator")->get())
      return sizeSlotBuilds.contains(&build);
   return SettingBase::getSetting<bool>("codegen.factorized.useHTVCache")->get();
}
void FTreeUtil::setSizeSlotBuilds(std::unordered_set<const FIterator*> builds) {
   sizeSlotBuilds = std::move(builds);
}
namespace {
// The current query's build iterators stored as PinnedIterator<N> (new generator); replaced by every CodegenFactorized::open.
std::unordered_set<const FIterator*> pinnedBuilds;
} // namespace
bool FTreeUtil::hashtableValueIsPinned(const FIterator& build) {
   return SettingBase::getSetting<bool>("codegen.factorized.useIRGenerator")->get() && pinnedBuilds.contains(&build);
}
void FTreeUtil::setPinnedBuilds(std::unordered_set<const FIterator*> builds) {
   pinnedBuilds = std::move(builds);
}
FWContainer FTreeUtil::getQualifiedStoredIteratorName(const FIterator& build) {
   if (!hashtableValueIsPinned(build))
      return getQualifiedIteratorName(build);
   return fw::fmt("{}::PinnedIterator{}", FTreeTranslator(build.getOwner()).classname(), build.getIteratorID());
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::getQualifiedHashtableViewName(const FIterator& iterator) {
   return fw::fmt("{}::FactorizedHashtableView{}", FTreeTranslator(iterator.getOwner()).classname(), iterator.getIteratorID());
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeUtil::getQualifiedIterationType(const FIterator& iterator) {
   if (iterator.getOwner().isComposedTree())
      return getQualifiedHashtableViewName(iterator);
   else
      return getQualifiedIteratorName(iterator);
}
// ---------------------------------------------------------------------------------------------------
size_t FTreeUtil::getComposedNodeId(const FIterator& composed, const FNode& node) {
   assert(!node.getIUs().empty());
   const FNode* owner = FTreeTranslator(composed.getOwner()).getIUOwner(*node.getIUs().front());
   assert(owner != nullptr && "the node's pivot IU is not contained in the composed tree");
   return owner->getNodeId();
}
// ---------------------------------------------------------------------------------------------------
const FNode* FTreeTranslator::getIUOwner(const factDB::IU& pivot) {
   std::function<const FNode*(const FNode&)> find_key = [&](const FNode& node) -> const FNode* {
      if (node.containsIU(pivot)) {
         return &node;
      } else {
         for (auto& child : node.getChildren()) {
            if (auto res = find_key(*child); res != nullptr)
               return res;
         }
      }
      return nullptr;
   };

   return find_key(tree_.getRootNode());
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::push_back(const FHandle& parentHandle, FHandle& childHandle, const OrderedIUSet& ius, const FWContainer& tlsLocal) {
   assert(!ius.empty());
   auto& pivot = *ius.front();
   const FNode* owner = getIUOwner(pivot);

   assert(ius.size() == owner->getIUs().size());
   return push_back_helper(*this, owner, parentHandle, childHandle, pivot, fw::iter(owner->getIUs()), tlsLocal);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::push_back(const FHandle& parentHandle, FHandle& childHandle, const IU& pivot, std::initializer_list<FWContainer>&& values, const FWContainer& tlsLocal) {
   const FNode* owner = getIUOwner(pivot);

   FWContainer printValues = fw::func([values, owner](FileWriter& o) {
      o << fw::pushSeparator(", ");
      for (auto iuIter = owner->getIUs().begin(); auto& val : values) {
         o << fw::separator() << fw::fmt("{}({})", (*iuIter)->type, val);
         ++iuIter;
      }
      o << fw::popSeparator();
   });

   assert(values.size() == owner->getIUs().size());
   return push_back_helper(*this, owner, parentHandle, childHandle, pivot, std::move(printValues), tlsLocal);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::getInsertHandleType() const {
   // the new subtree is inserted at a child of the chain of merged nodes
   // the root of the new subtree is never a merge node.
   const FNode* insertionPos = &tree_.getRootNode();
   while (insertionPos->getMergedNode()) {
      insertionPos = insertionPos->getMergedNode();
   }
   // the insertion pos may have multiple children, but the last one corresponds to the inserted subtree.
   // The new generator stores only the element (a PinnedCursor): the probe reads the handle, never steps it.
   if (SettingBase::getSetting<bool>("codegen.factorized.useIRGenerator")->get())
      return fw::fmt("PinnedCursor<{}::{}>", classname(), FTreeUtil(*insertionPos).listType());
   return fw::lc(classname(), "::", FTreeUtil(*insertionPos).iteratorType());
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::reserve(const FHandle& handle, const IU& pivot, const FWContainer& size) {
   assert(!tree_.getRootNode().containsIU(pivot));
   return fw::fmt("{}.reserve({}, {}, {})", name_, handle.gen(), iuEnum(pivot), size);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::appendEmptyTree(const FHandle& handle, const FWContainer& tlsLocal, bool useHandleStorage) {
   assert(getFTree().getTopIterator() != nullptr);
   auto topIter = FIteratorTranslator::getDefaultName(*getFTree().getTopIterator());
   auto useHTV = getHTVModeSetting();
   assert(SettingBase::getSetting<bool>("codegen.factorized.tlsBase")->get() != tlsLocal.isNOP());
   if (useHTV != HTVMode::NONE && getFTree().getTopTree()->isComposedTree() && useHandleStorage) {
      return fw::fmt("auto {} = {}.appendEmptyTreeHTV({}, {}, {});", handle.gen(), name_, std::move(topIter), tlsLocal, handleStorage());
   } else if (useHTV != HTVMode::NONE && getFTree().getTopTree()->isComposedTree() && !useHandleStorage) {
      return fw::fmt("auto [{}, {}] = {}.appendEmptyTreeHTV({}, {});", handle.gen(), handleStorage(), name_, std::move(topIter), tlsLocal);
   } else if (tlsLocal.isNOP() && useHandleStorage) {
      return fw::fmt("auto {} = {}.appendEmptyTree({}, {});", handle.gen(), name_, std::move(topIter), handleStorage());
   } else if (useHandleStorage) {
      assert(!tlsLocal.isNOP());
      return fw::fmt("auto {} = {}.appendEmptyTree({}, {}, {});", handle.gen(), name_, std::move(topIter), tlsLocal, handleStorage());
   } else if (tlsLocal.isNOP()) {
      assert(!useHandleStorage);
      return fw::fmt("auto [{}, {}] = {}.appendEmptyTree({});", handle.gen(), handleStorage(), name_, std::move(topIter));
   } else {
      return fw::fmt("auto [{}, {}] = {}.appendEmptyTree({}, {});", handle.gen(), handleStorage(), name_, std::move(topIter), tlsLocal);
   }
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::insertAsChild(const FHandle& handle, bool useInsertHandleStorage, bool cachedHTV) {
   assert(getFTree().getLowerIterator() != nullptr);
   auto useHTV = getHTVModeSetting();
   auto toInsertIterator = FIteratorTranslator::getDefaultName(*getFTree().getLowerIterator());
   const bool useIRGenerator = SettingBase::getSetting<bool>("codegen.factorized.useIRGenerator")->get();
   // The new generator's insertAsChild takes the parent element (GenInsertAsChild.cpp), whatever holds it: an append
   // handle or a hashtable's pinned bottom-insert handle. Moved into the returned fmt: an lvalue argument is kept by reference.
   FWContainer parent = useIRGenerator ? fw::fmt("*{}", handle.gen()) : handle.gen();
   if (useHTV == HTVMode::LAZY && hasInsertIndexNode()) {
      return fw::fmt("{}.insertAsChild({}, {});", name_, std::move(parent), std::move(toInsertIterator));
   }

   if (cachedHTV && FTreeUtil::hashtableValueHasSizeSlot(*getFTree().getLowerIterator()))
      toInsertIterator = fw::lc("std::get<1>(", std::move(toInsertIterator), ")");
   // The new IR generator (GenInsertAsChild.cpp) always emits a struct method literally named
   // `insertAsChild`, regardless of whether the lower tree is composed -- it already accepts the composed
   // tree's own FactorizedIterator<N>& as `toInsert` directly in that case, matching what's passed here
   // unchanged. Old's separate `insertAsChildHTV`/`insertAsChildHTVLazy` struct methods
   // (generator/fnode/InsertAsChildHTV.hpp) are old-generator-only; naming the call after them under the new
   // generator names a method that was never emitted. Mirrors GenAppendEmptyTree.cpp's own `htvNamed` case
   // distinction for the equivalent appendEmptyTree/appendEmptyTreeHTV naming.
   if (!useIRGenerator && useHTV == HTVMode::HTV && getFTree().getLowerTree()->isComposedTree()) {
      return fw::fmt("{}.insertAsChildHTV({}, {});", name_, handle.gen(), std::move(toInsertIterator));
   } else if (!useIRGenerator && useHTV == HTVMode::LAZY && getFTree().getLowerTree()->isComposedTree()) {
      return fw::fmt("{}.insertAsChildHTVLazy({}, {});", name_, handle.gen(), std::move(toInsertIterator));
   } else if (useInsertHandleStorage) {
      return fw::fmt("{}.insertAsChild({}, {}, {});", name_, std::move(parent), std::move(toInsertIterator), insertHandleStorage());
   } else {
      return fw::fmt("{}.insertAsChild({}, {});", name_, std::move(parent), std::move(toInsertIterator));
   }
}
// ---------------------------------------------------------------------------------------------------
FWContainer FIteratorTranslator::get(const IU& iu) {
   assert(iterator.getIteratedIUs().contains(iu));
   return fw::fmt("{}.get<{}::{}>()", name(), FTreeTranslator(iterator.getOwner()).classname(), iu);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::hashtableViewIter() const {
   return fw::fmt("hashTableViewIter{}", getFTree().getRootNode().getNodeId());
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::constructHashtableView(const algebra::HashTableTranslator& ht, const FWContainer& htIter) const {
   assert(getFTree().isComposedTree());
   auto mergingIterator = getMergingIteratorTranslator();
   auto mergingIteratorName = FIteratorTranslator::getDefaultName(*tree_.getMergingIterator()); // cannot use translator since it is destructed
   auto upperIteratorName = FIteratorTranslator::getDefaultName(*tree_.getTopIterator());
   auto lowerIteratorName = FIteratorTranslator::getDefaultName(*tree_.getLowerIterator());
   return fw::fmt("{} {} {{ {}, {}, {} }};", mergingIterator.getQualifiedHashtableViewName(), std::move(mergingIteratorName), std::move(upperIteratorName), ht.name(), htIter);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::constructHashtableView(const algebra::HashTableTranslator& ht, const FWContainer& htIter, const FIteratorTranslator& mergingIterator) const {
   assert(getFTree().isComposedTree());
   // auto mergingIteratorName = FIteratorTranslator::getDefaultName(*tree_.getMergingIterator()); // cannot use translator since it is destructed
   auto upperIteratorName = FIteratorTranslator::getDefaultName(*tree_.getTopIterator());
   auto lowerIteratorName = FIteratorTranslator::getDefaultName(*tree_.getLowerIterator());
   return fw::fmt("{} {} {{ {}, {}, {} }};", mergingIterator.getQualifiedHashtableViewName(), mergingIterator.instanceName, std::move(upperIteratorName), ht.name(), htIter);
}
// ---------------------------------------------------------------------------------------------------
FWContainer FTreeTranslator::constructMergingIterator(FIteratorTranslator& mergingIterator) const {
   assert(getFTree().isComposedTree());
   auto upperIteratorName = FIteratorTranslator::getDefaultName(*tree_.getTopIterator());
   auto lowerIteratorName = FIteratorTranslator::getDefaultName(*tree_.getLowerIterator());
   if (getHTVModeSetting() == HTVMode::NONE && FTreeUtil::hashtableValueHasSizeSlot(*tree_.getLowerIterator())) {
      lowerIteratorName = fw::lc("std::get<1>(", std::move(lowerIteratorName), ")");
   }
   return fw::fmt("{} {} {{ {}, {} }};", mergingIterator.getQualifiedIteratorName(), mergingIterator.name(), std::move(upperIteratorName), std::move(lowerIteratorName));
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FTreeTranslator::getIteratorTranslator(const FIterator& iter, FWContainer instanceName) const {
   if (instanceName.isNOP())
      instanceName = FIteratorTranslator::getDefaultName(iter);
   return FIteratorTranslator(*this, iter, std::move(instanceName));
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FTreeTranslator::getFrontIteratorTranslator(FWContainer instanceName) const {
   return getIteratorTranslator(tree_.getIterators().front(), std::move(instanceName));
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FTreeTranslator::getMergingIteratorTranslator(FWContainer instanceName) const {
   assert(getFTree().getMergingIterator() != nullptr);
   return getIteratorTranslator(*tree_.getMergingIterator(), std::move(instanceName));
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FTreeTranslator::getTopIteratorTranslator(FWContainer instanceName) const {
   assert(getFTree().getTopIterator() != nullptr);
   return getIteratorTranslator(*getFTree().getTopIterator(), std::move(instanceName));
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FTreeTranslator::getLowerIteratorTranslator(FWContainer instanceName) const {
   assert(getFTree().getLowerIterator() != nullptr);
   return getIteratorTranslator(*getFTree().getLowerIterator(), std::move(instanceName));
}
// ---------------------------------------------------------------------------------------------------
bool FTreeTranslator::hasComposedSubiterator() const {
   auto available = tree_.collectComposedAvailableNodes();
   auto& mergingIterator = tree_.getMergingIterator() ? *tree_.getMergingIterator() : tree_.getIterators().front();
   auto required = mergingIterator.getRequiredNodeIDs();
   for (auto& id : required) {
      if (!available.contains(id))
         return true;
   }
   return false;
}
// ---------------------------------------------------------------------------------------------------
FIteratorTranslator FIteratorTranslator::getReferencedIteratorTranslator(FWContainer name) const {
   assert(iterator.hasReferencedIterator());
   if (name.isNOP())
      name = getDefaultName(iterator.getReferencedIterator());
   FIteratorTranslator translator(iterator.getReferencedIterator(), std::move(name));
   translator.ftreeName = fw::lc(ftreeName);
   return translator;
}
// ---------------------------------------------------------------------------------------------------
