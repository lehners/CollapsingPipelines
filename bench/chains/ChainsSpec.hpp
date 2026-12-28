#pragma once
// ---------------------------------------------------------------------------------------------------
#include "factDB/algebra/JoinMode.hpp"
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
// ---------------------------------------------------------------------------------------------------
namespace factDB::chains {
// ---------------------------------------------------------------------------------------------------
/// One configuration of the chain microbenchmark. Every query starts with `B ⋈ S` on S.b = B.a (B the build side),
/// so each probing S tuple finds a hash chain of exactly `fanout` B tuples:
/// - `L<fanout>`: top-insert, S above, B's chain below it;
/// - `P<fanout>`: bottom-insert, every S tuple (`share` per key) is inserted below its `fanout` matching B tuples; no
///   hash chain lies below the inserted tuples, which isolates shared bottom-insert lists (Collapsing).
/// Each further join adds a relation J_i (`acc` is the result so far):
/// - `ti`: top-insert `acc ⋈ J_i`, acc is materialized as the build side and J_i probes it (left-deep);
/// - `tr`: top-insert `J_i ⋈ acc`, J_i is built and acc keeps probing (right-deep);
/// - `bi`: bottom-insert `J_i ⋈ acc`, J_i is built and forms the upper part.
/// J_i joins on S.a (`s`), on B.b (`c`, needs every chain element) or on the shared key S.b = B.a (`k`, every relation
/// then has the same number of tuples per key value, as in chainsUniform).
/// Each joined value has exactly `fanout` J_i tuples: the result size is rows * fanout * prod(J_i fanouts).
struct ChainsSpec {
   struct Join {
      algebra::JoinMode mode;
      size_t fanout;
      /// Join on the chain's column B.b instead of S.a
      bool onChain;
      /// Join on the shared key S.b instead of S.a
      bool onSharedKey = false;
      /// Top-insert with J_i as the build side (`tr`) instead of the result so far (`ti`)
      bool rightDeep = false;
   };

   /// |S|
   size_t rows;
   /// Chain length: B tuples per S tuple (with `bottomInsert`: the parents of each S tuple)
   size_t fanout;
   /// S tuples per join key; |B| = rows / share * fanout. Defaults to fanout, so that |B| = |S|.
   size_t share;
   std::vector<Join> joins;
   /// `B ⋈ S` as a bottom-insert (`P<fanout>`) instead of a top-insert (`L<fanout>`)
   bool bottomInsert = false;

   /// The relations J_i are chains2..chains7.
   static constexpr size_t maxJoins = 6;

   /// Parses `{L|P}<fanout>[-m<share>](-{ti|tr|bi}<fanout>{s|c|k})*`, e.g. `L16-ti1s-bi4s`, `L8-tr8k` or `P8-m4`.
   static std::optional<ChainsSpec> parse(std::string_view spec, size_t rows, std::string* error = nullptr);

   /// The spec in the syntax parse() reads.
   std::string toString() const;
   /// The query name: chains_r<rows>_<spec>, with '-' as '_'.
   std::string queryName() const;
};
// ---------------------------------------------------------------------------------------------------
} // namespace factDB::chains
// ---------------------------------------------------------------------------------------------------
