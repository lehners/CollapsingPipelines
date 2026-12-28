#include "factDB/newftree/templates/NodeCursor.hpp"
#include <gtest/gtest.h>
// ---------------------------------------------------------------------------------------------------
// Compile-time checks for templates/NodeCursor.hpp's runtime bases: NodeCursor/SteppingCursor are the contract
// every generated Iterate<N> static_asserts, so each base satisfying (or deliberately failing) them is the test.
// ---------------------------------------------------------------------------------------------------
namespace {
// ---------------------------------------------------------------------------------------------------
struct MockCursor {
   int value = 0;
   int operator*() const { return value; }
   MockCursor& operator++() {
      ++value;
      return *this;
   }
   bool isLast() const { return value < 0; }
   void setEnd() { value = -1; }
   bool operator==(const MockCursor&) const = default;
};
struct MockListT {
   using Iterator = MockCursor;
};
// ---------------------------------------------------------------------------------------------------
struct MockOwner {};
// refCursor()/element() are node-specific and not on the base; a derived struct completes FixedCursor, like this
// stand-in for a generated one.
struct FixedDerived : factDB::FixedCursor<MockOwner> {
   using FixedCursor::FixedCursor;
   int dummy = 0;
   const int& refCursor() const { return dummy; }
   int element() const { return dummy; }
};
} // namespace
// ---------------------------------------------------------------------------------------------------
static_assert(factDB::NodeCursor<factDB::ListCursor<MockListT>>);
static_assert(factDB::SteppingCursor<factDB::ListCursor<MockListT>>);

static_assert(factDB::NodeCursor<factDB::RefCursor<factDB::ListCursor<MockListT>>>);
static_assert(factDB::SteppingCursor<factDB::RefCursor<factDB::ListCursor<MockListT>>>);

// The bare base intentionally does NOT satisfy NodeCursor -- refCursor()/element() are node-specific and
// supplied by the derived struct (see NodeCursor.hpp's doc comment on FixedCursor).
static_assert(!factDB::NodeCursor<factDB::FixedCursor<MockOwner>>);
static_assert(factDB::NodeCursor<FixedDerived>);
static_assert(!factDB::SteppingCursor<FixedDerived>); // steps == false: no stepping, by design

// A RefCursor wrapping a Fixed cursor stays non-stepping: it inherits Inner::steps, which constrains
// operator++/isLast/setEnd.
static_assert(factDB::NodeCursor<factDB::RefCursor<FixedDerived>>);
static_assert(!factDB::SteppingCursor<factDB::RefCursor<FixedDerived>>);
// ---------------------------------------------------------------------------------------------------
TEST(TestNodeCursor, ListCursorWalksAndFlattens) {
   factDB::ListCursor<MockListT> cursor{MockCursor{5}};
   EXPECT_EQ(cursor.element(), 5);
   ++cursor;
   EXPECT_EQ(cursor.element(), 6);
   EXPECT_FALSE(cursor.isLast());
   cursor.setEnd();
   EXPECT_TRUE(cursor.isLast());
}
// ---------------------------------------------------------------------------------------------------
TEST(TestNodeCursor, RefCursorFlattensRefCursorInsteadOfAccumulating) {
   factDB::RefCursor<factDB::ListCursor<MockListT>> wrapped{factDB::ListCursor<MockListT>{MockCursor{3}}};
   // refCursor() must be the innermost list cursor (MockCursor), not the wrapped ListCursor, so that indirection does
   // not accumulate across wrappers.
   static_assert(std::same_as<decltype(wrapped.refCursor()), const MockCursor&>);
   EXPECT_EQ(wrapped.element(), 3);
   ++wrapped;
   EXPECT_EQ(wrapped.element(), 4);
}
// ---------------------------------------------------------------------------------------------------
