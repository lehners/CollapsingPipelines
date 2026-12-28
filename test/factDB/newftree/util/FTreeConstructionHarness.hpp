#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FTree.hpp"
#include "factDB/queryc/writer/FileWriter.hpp"
#include <functional>
// ---------------------------------------------------------------------------------------------------
namespace factDB::test {
// ---------------------------------------------------------------------------------------------------
/// Wraps `body` (expected: `tree.printConstruction(out)`) in `extern "C" factDB::FTree buildExportedTree()`,
/// compiles it like FTreeTestHarness.cpp does, calls that function and returns the rebuilt tree.
/// Compare it with the original using ftreeStructurallyEqual().
FTree compileAndBuildExportedTree(const std::function<void(FileWriter&)>& body);

/// Compares topology, IUs (by table, column, type) and isComposedTree(); IU order within a node matters, child order
/// does not. FTree::operator== cannot be used: it compares IU pointers, and the rebuilt tree has its own IUs.
/// Merge ancestry and per-node composition markers are not compared.
bool ftreeStructurallyEqual(const FTree& a, const FTree& b);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::test
