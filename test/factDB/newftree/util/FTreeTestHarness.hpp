#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/newftree/FTree.hpp"
#include "factDB/queryc/writer/FileWriter.hpp"
#include <functional>
#include <string>
// ---------------------------------------------------------------------------------------------------
namespace factDB::test {
// ---------------------------------------------------------------------------------------------------
/// Resets node ids (as the query pipeline does before codegen), calls `build()` and returns the struct code that
/// gen::genStruct emits for the tree, without compiling it. Useful to see what a hand-built tree generates (e.g.
/// whether a node got an Adopted cursor) before writing assertions against it.
std::string generateStructCode(const std::function<FTree()>& build);

/// Generates, compiles and runs a hand-built FTree without SQL, optimizer or dataset. `build` constructs the tree
/// after a node id reset; capture the ids `interaction` needs (e.g. for `FactorizedTable{rootId}`) in its closure.
/// `interaction` writes the body of the generated query(): fill the struct with push_back, call the method under
/// test and check it with factDB::assert. Returns what query() wrote to `out_stream`.
std::string runFTreeTest(const std::function<FTree()>& build, const std::function<void(FileWriter&)>& interaction);
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::test
