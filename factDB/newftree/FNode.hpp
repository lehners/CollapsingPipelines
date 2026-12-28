#pragma once
// ---------------------------------------------------------------------------------------------------
#include "FNode.hpp"
#include "factDB/infra/Config.hpp"
#include "factDB/infra/IUSet.hpp"
#include "factDB/queryc/writer/FWUtil.hpp"
#include <list>
#include <memory>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB {
// ---------------------------------------------------------------------------------------------------
class FNodeOwning;
class FIterator;
// ---------------------------------------------------------------------------------------------------
class FNode {
   friend class FNodeOwning;
   friend class FNodeReferencing;

   public:
   using ChildrenList = std::list<std::unique_ptr<FNode>>;
   using NodeIdType = std::size_t;

   enum FactorizedNodeType { Reference,
                             Owning,
                             Merged,
                             Index };

   FactorizedNodeType type;

   explicit FNode(FactorizedNodeType t) noexcept : type(t) {};
   virtual ~FNode();

   bool operator==(const FNode& other) const;
   void print(FileWriter& out = fw::silentCout, bool printNodeId = true, FWContainer subgraphName = fw::nop()) const;

   virtual FNodeOwning& getOwningNode() = 0;
   virtual const FNodeOwning& getOwningNode() const = 0;

   virtual FNode& addToMergedNode(FNode& child) = 0;
   virtual void addChild(FNode& child, bool referencing = true) = 0;
   virtual FNode& addChild() = 0;
   virtual FNode& addChild(const FIterator& iterator);

   virtual void setComposedNode(const FIterator* composedIterator_) = 0;

   virtual void registerBeforeNode(const FNode& /*node*/) {}
   virtual FNode& addIUs(const OrderedIUSet& insertedIUs) = 0;
   virtual bool containsIU(const IU& iu) const = 0;
   virtual bool containsIU(const IU* iu) const { return containsIU(*iu); }
   virtual NodeIdType getNodeId() const = 0;
   virtual FNode* getMergedNode() const = 0;

   virtual bool needsLock() const = 0;
   bool isLeaf() const { return getChildren().empty(); }
   [[nodiscard]] virtual const FIterator* getComposed() const = 0;

   [[nodiscard]] virtual ChildrenList& getChildren() = 0;
   [[nodiscard]] virtual const ChildrenList& getChildren() const = 0;
   [[nodiscard]] virtual const OrderedIUSet& getIUs() const = 0;

   [[nodiscard]] virtual bool isRequired(const FIterator& iterator) const = 0;
   [[nodiscard]] bool isRequiredByReferenceIterator(const FIterator& iterator) const;
   [[nodiscard]] virtual std::vector<const FNode*> getCollectedNodes() const = 0;

   [[nodiscard]] bool hasLostComposition() const;
   [[nodiscard]] virtual bool referencesIndexNode() const = 0;
   [[nodiscard]] virtual FNode& getReferencedNode() { return *this; }
   [[nodiscard]] virtual const FNode& getReferencedNode() const { return *this; }
   /// The iterator of the index this node is backed by, or nullptr if the node has storage of its own in
   /// this tree. Unlike referencesIndexNode(), this does not propagate through the collected nodes of a
   /// merged node: a merged node is materialized here, so it owns a real list.
   [[nodiscard]] virtual const FIterator* getIndexIterator() const { return nullptr; }

   static void resetFNodeId();
};
// ---------------------------------------------------------------------------------------------------
class FNodeOwning : public FNode {
   friend class FNodeReferencing;

   // the id of the node
   NodeIdType nodeID;
   // the IUs held in this node
   OrderedIUSet ius = {};
   // the children of this node
   ChildrenList children = {};
   // the set of dependent IUs, i.e. IUs in the child nodes
   IUSet dependentIUs = {};

   // has the list to be lockable?
   bool isNeedLock = false;
   // reference to the merged child node, if exist
   FNode* mergedChild = nullptr;

   // the iterator of the composed (HTV) tree behind this node, nullptr if there is none
   const FIterator* composedIterator = nullptr;

   public:
   FNodeOwning() noexcept;
   FNodeOwning(FNodeOwning&&) = default;
   ~FNodeOwning() override = default;

   bool operator==(const FNodeOwning& other) const;

   FNodeOwning& getOwningNode() override { return *this; }
   const FNodeOwning& getOwningNode() const override { return *this; }
   FNode& addToMergedNode(FNode& child) override;
   void addChild(FNode& child, bool referencing = true) override;
   FNode& addChild() override;
   FNode& addChild(const FIterator& iterator) override;

   void setComposedNode(const FIterator* composedIterator_) override { composedIterator = composedIterator_; }

   FNode& addIUs(const factDB::OrderedIUSet& insertedIUs) override;
   bool containsIU(const IU& iu) const override { return ius.contains(iu); }
   NodeIdType getNodeId() const override { return nodeID; }
   FNode* getMergedNode() const override { return mergedChild; }

   bool needsLock() const override { return isNeedLock; }
   void setRequiresLock() { isNeedLock = true; }

   [[nodiscard]] ChildrenList& getChildren() override { return children; }
   [[nodiscard]] const ChildrenList& getChildren() const override { return children; }
   [[nodiscard]] const OrderedIUSet& getIUs() const override { return ius; }
   [[nodiscard]] bool isRequired(const FIterator& iterator) const override;
   [[nodiscard]] std::vector<const FNode*> getCollectedNodes() const override { return {}; }
   [[nodiscard]] const FIterator* getComposed() const override { return composedIterator; }
   [[nodiscard]] bool referencesIndexNode() const override { return false; }
};
// ---------------------------------------------------------------------------------------------------
class FNodeReferencing : public FNode {
   // the referenced node: usually its owning node, but an index-backed node is kept as such -- its storage
   // is the hashtable chain, not a list of the tree the index points into. Flattening it would drop the
   // index for every merge after the first, since getIndexIterator() resolves through the referenced node.
   FNode& referencedNode;

   public:
   FNodeReferencing(FNode& ref) noexcept : FNode(Reference), referencedNode(ref.type == Reference ? static_cast<FNodeReferencing&>(ref).referencedNode : ref) {}
   ~FNodeReferencing() override = default;

   FNodeOwning& getOwningNode() override { return referencedNode.getOwningNode(); }
   const FNodeOwning& getOwningNode() const override { return referencedNode.getOwningNode(); }

   FNode& addToMergedNode(FNode&) override { unreachable(); };
   void addChild(FNode&, bool) override { unreachable(); }
   FNode& addChild() override { unreachable(); }

   FNode& addIUs(const factDB::OrderedIUSet& insertedIUs) override {
      // not referencedNode: FNodeIndex::addIUs() is unreachable()
      getOwningNode().addIUs(insertedIUs);
      return *this;
   }
   bool containsIU(const IU& iu) const override { return referencedNode.containsIU(iu); }
   NodeIdType getNodeId() const override { return referencedNode.getNodeId(); }
   FNode* getMergedNode() const override { return referencedNode.getMergedNode(); }
   // not referencedNode: FNodeIndex::needsLock() hardcodes true
   bool needsLock() const override { return getOwningNode().needsLock(); }

   [[nodiscard]] ChildrenList& getChildren() override { return referencedNode.getChildren(); }
   [[nodiscard]] const ChildrenList& getChildren() const override { return referencedNode.getChildren(); }
   [[nodiscard]] const OrderedIUSet& getIUs() const override { return referencedNode.getIUs(); }
   [[nodiscard]] bool isRequired(const FIterator& iterator) const override { return referencedNode.isRequired(iterator); }
   [[nodiscard]] std::vector<const FNode*> getCollectedNodes() const override { return {&referencedNode}; }
   [[nodiscard]] const FIterator* getComposed() const override { return getOwningNode().getComposed(); }
   void setComposedNode(const FIterator*) override { unreachable(); }
   [[nodiscard]] bool referencesIndexNode() const override { return referencedNode.referencesIndexNode(); }
   [[nodiscard]] const FIterator* getIndexIterator() const override { return referencedNode.getIndexIterator(); }

   [[nodiscard]] FNode& getReferencedNode() override { return referencedNode; }
   [[nodiscard]] const FNode& getReferencedNode() const override { return referencedNode; }
};
// ---------------------------------------------------------------------------------------------------
class FNodeIndex : public FNode {
   public:
   const FIterator& iterator;

   FNodeIndex(const FIterator& iterator_) noexcept : FNode(Index), iterator(iterator_) {}
   ~FNodeIndex() override = default;

   FNodeOwning& getOwningNode() override;
   const FNodeOwning& getOwningNode() const override;

   FNode& addToMergedNode(FNode&) override { unreachable(); };
   void addChild(FNode&, bool) override { unreachable(); }
   FNode& addChild() override { unreachable(); }

   FNode& addIUs(const factDB::OrderedIUSet&) override { unreachable(); }
   bool containsIU(const IU& iu) const override { return getOwningNode().containsIU(iu); }
   NodeIdType getNodeId() const override { return getOwningNode().getNodeId(); }
   FNode* getMergedNode() const override { return getOwningNode().getMergedNode(); }
   bool needsLock() const override { return true; }

   [[nodiscard]] ChildrenList& getChildren() override { return getOwningNode().getChildren(); }
   [[nodiscard]] const ChildrenList& getChildren() const override { return getOwningNode().getChildren(); }
   [[nodiscard]] const OrderedIUSet& getIUs() const override { return getOwningNode().getIUs(); }
   [[nodiscard]] bool isRequired(const FIterator& iterator_) const override { return getOwningNode().isRequired(iterator_); }
   [[nodiscard]] std::vector<const FNode*> getCollectedNodes() const override { return {&getOwningNode()}; }
   [[nodiscard]] const FIterator* getComposed() const override { return getOwningNode().getComposed(); }
   void setComposedNode(const FIterator*) override { unreachable(); }
   [[nodiscard]] bool referencesIndexNode() const override { return true; }
   [[nodiscard]] const FIterator* getIndexIterator() const override { return &iterator; }
};
// ---------------------------------------------------------------------------------------------------
class FNodeMerged : public FNode {
   // the node holding the IUs and children of this merged node
   FNodeOwning mergedNode = {};
   std::vector<const FNode*> collectedNodes = {};

   public:
   FNodeMerged() noexcept : FNode(Merged) {}
   FNodeMerged(FNodeOwning&& node) noexcept : FNode(Merged), mergedNode(std::move(node)) {}
   FNodeMerged(FNodeMerged&&) = default;
   ~FNodeMerged() override = default;

   bool operator==(const FNodeMerged& other) const;

   FNodeOwning& getOwningNode() override { return mergedNode; }
   const FNodeOwning& getOwningNode() const override { return mergedNode; }
   FNode& addToMergedNode(FNode& child) override;
   void addChild(FNode& child, bool referencing = true) override { mergedNode.addChild(child, referencing); }
   FNode& addChild() override { return mergedNode.addChild(); }

   void registerBeforeNode(const FNode& node) override { collectedNodes.push_back(&node); }
   FNode& addIUs(const factDB::OrderedIUSet& insertedIUs) override {
      mergedNode.addIUs(insertedIUs);
      return *this;
   }
   FNode* getMergedNode() const override { return mergedNode.getMergedNode(); }
   bool containsIU(const IU& iu) const override { return mergedNode.containsIU(iu); }
   NodeIdType getNodeId() const override { return mergedNode.getNodeId(); }

   bool needsLock() const override { return mergedNode.needsLock(); }
   void setRequiresLock() { mergedNode.setRequiresLock(); }
   void setComposedNode(const FIterator* composedIterator) override { getOwningNode().setComposedNode(composedIterator); }

   [[nodiscard]] ChildrenList& getChildren() override { return mergedNode.getChildren(); }
   [[nodiscard]] const ChildrenList& getChildren() const override { return mergedNode.getChildren(); }
   [[nodiscard]] const OrderedIUSet& getIUs() const override { return mergedNode.getIUs(); }
   [[nodiscard]] bool isRequired(const FIterator& iterator) const override { return mergedNode.isRequired(iterator); }
   [[nodiscard]] const FIterator* getComposed() const override { return getOwningNode().getComposed(); }

   [[nodiscard]] std::vector<const FNode*> getCollectedNodes() const override { return collectedNodes; }
   [[nodiscard]] bool referencesIndexNode() const override {
      for (auto& n : collectedNodes)
         if (n->referencesIndexNode())
            return true;
      return false;
   }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB
// ---------------------------------------------------------------------------------------------------