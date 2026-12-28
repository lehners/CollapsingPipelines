#ifndef H_factdb_algebra_binaryOperator
#define H_factdb_algebra_binaryOperator
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/Operator.hpp"
#include "factDB/infra/IUSet.hpp"
#include <memory>
// ---------------------------------------------------------------------------------------------------
namespace factDB::algebra {
// ---------------------------------------------------------------------------------------------------
class BinaryOperator : public Operator {
   /// Base class of the operators with two children
   protected:
   // Left Child operator
   std::unique_ptr<Operator> leftChild;
   // Right Child operator
   std::unique_ptr<Operator> rightChild;

   // Total ius required, eventually (superset of the flat-required ius)
   IUSet parentRequiredTotal;

   public:
   BinaryOperator(OperatorType otype_, std::unique_ptr<Operator> leftChild_, std::unique_ptr<Operator> rightChild_)
      : Operator(otype_), leftChild(std::move(leftChild_)), rightChild(std::move(rightChild_)) {};
   ~BinaryOperator() = default;

   public:
   [[nodiscard]] inline const std::unique_ptr<Operator>& getLeftChild() const { return leftChild; }
   [[nodiscard]] inline const std::unique_ptr<Operator>& getRightChild() const { return rightChild; }
   [[nodiscard]] inline std::unique_ptr<Operator>& getLeftChild() { return leftChild; }
   [[nodiscard]] inline std::unique_ptr<Operator>& getRightChild() { return rightChild; }

   [[nodiscard]] OrderedIUSet collectIUs() const override;

   [[nodiscard]] inline const IUSet& getParentRequiredTotal() const { return parentRequiredTotal; }
   [[nodiscard]] inline IUSet getLeftRequiredTotal() const { return leftChild->mustProduceTotal(); }
   [[nodiscard]] inline IUSet getRightRequiredTotal() const { return rightChild->mustProduceTotal(); }
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::algebra
// ---------------------------------------------------------------------------------------------------
#endif // H_factdb_algebra_binaryOperator
