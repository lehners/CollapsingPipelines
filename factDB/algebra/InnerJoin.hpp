#ifndef H_factdb_algebra_innerJoin
#define H_factdb_algebra_innerJoin
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/BinaryOperator.hpp"
#include "factDB/algebra/JoinMode.hpp"
#include "factDB/infra/IUSet.hpp"
// ---------------------------------------------------------------------------------------------------
// clang-format off
// ---------------------------------------------------------------------------------------------------
namespace factDB { class JoinConditionList; }
// ---------------------------------------------------------------------------------------------------
// clang-format on
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra {
// ---------------------------------------------------------------------------------------------------
class InnerJoin : public BinaryOperator {
   private:
   // The join condition
   std::unique_ptr<JoinConditionList> joinCondition;

   // IUs that must be produced flat (pipelined) in the current pipe, right now
   IUSet parentRequiredFlat;
   IUSet parentRequiredTotal;

   JoinType joinType = JoinType::Inner;
   JoinMode joinMode = JoinMode::TopInsert;

   public:
   /// The optimizer's count of the tuples required from the left (build) and right side (FactorizedEstimator), or
   /// unknownCount.
   static constexpr size_t unknownCount = ~size_t{0};
   size_t leftRequiredTuples = unknownCount;
   size_t rightRequiredTuples = unknownCount;

   InnerJoin(std::unique_ptr<Operator> leftChild, std::unique_ptr<Operator> rightChild, std::unique_ptr<JoinConditionList> joinCondition, JoinMode mode = JoinMode::BottomInsert);

   void prepare(visitors::AlgebraVisitor& visitor, IUSet& requiredFlat, Operator* consumer, const IUSet& requiredTotal) override;
   void produce(visitors::AlgebraVisitor& visitor) const override;
   void produce(visitors::AlgebraVisitor& visitor) override;
   void consume(const visitors::ConsumeStage, visitors::AlgebraVisitor& visitor, const Operator* caller) const override;

   [[nodiscard]] OrderedIUSet collectIUs() const override;

   [[nodiscard]] inline const JoinConditionList& getJoinCondition() const { return *joinCondition.get(); }
   [[nodiscard]] inline JoinConditionList& getJoinCondition() { return *joinCondition.get(); }

   IUSet mustProduceTotal() const override { return parentRequiredTotal; }
   IUSet mustProduceFlat() const override { return parentRequiredFlat; }

   void setJoinMode(JoinMode mode) { joinMode = mode; }
   void setJoinType(JoinType type) { joinType = type; }
   [[nodiscard]] JoinMode getJoinMode() const { return joinMode; }
   [[nodiscard]] JoinType getJoinType() const { return joinType; }

   static InnerJoin* dynCast(Operator* op) { return dynCastTemplate<Operator::InnerJoin, InnerJoin>(op); }
   static const InnerJoin* dynCast(const Operator* op) { return dynCastTemplate<Operator::InnerJoin, const InnerJoin>(op); }

   static std::string_view toString(const JoinMode mode);
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra
// ---------------------------------------------------------------------------------------------------
#endif // H_factdb_algebra_innerJoin
