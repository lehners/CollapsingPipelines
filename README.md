# FactDB - a relational factorized query engine

FactDB is a high-performance relational database engine that focuses on query execution.
It implements a traditional, flat query engine with table scans, hash joins, and count(*) aggregations.
It supports also normal printing of the results.

The flat engine is extended to a **factorized execution engine** that supports with the same capabilities.
It is described in the paper "Collapsing Telescopes: Factorized Joins That Store per Key, Not per Match". How to reproduce it: see [Reproducing the paper](#reproducing-the-paper).

## Overview

FactDB is built in C++23 and provides:

- **SQL Query Support**: SQL parsing and execution capabilities
- **Factorized Computation**: Factorized query execution for complex join operations
- **Code Generation**: JIT-style compilation for query performance optimization
- **Benchmarking Suite**: Comprehensive benchmarking tools for performance analysis and evaluation
- **Multi-threaded Execution**: Parallel query execution using Intel TBB

## Key Components

The rough structure of the project is as follows:

- `bench/` **Benchmarking**: Tools for running and analyzing benchmarks (SSB, CE, microbenchmarks)
- `factDB/` **Database Core**: Main database engine with schema management and query execution
- `infra/` **Infrastructure**: Core utilities including allocators, data generators, and configuration
- `factDB/algebra/` **Algebra**: Query algebra operators (joins, selections, scans, etc.)
- `factDB/gen/` **Generated Query files**: Generated files for query execution
- `factDB/infra/` **Infrastructure**: More infrastructure code related to the database engine
- `factDB/newftree/` **F-Tree code generation**: Logic to generate code for f-representations, see [Finding your way in the code generator](#finding-your-way-in-the-code-generator)
- `factDB/opt/` **Query Optimizer**: Join ordering and cardinality estimation; existing plans are read from the cache `factDB/gen/estimates.db`
- `factDB/parser/` **Parser**: SQL parsing using Bison/Flex
- `factDB/queryc/` **Query Compilation**: Query code compilation utils
- `factDB/schemac/` **Schema Compilation**: Code to generate code for table schemas
- `factDB/statement/` **SQL Statement Handler**: Representations and handling of SQL statements
- `factDB/util/` **Utility functionality**: Utility functions and classes used across the project

## Installation

### Prerequisites

Install required system dependencies (package names of Ubuntu 26.04):

```shell
sudo apt-get install git cmake ninja-build gcc-15 g++-15 flex bison libgtest-dev libfmt-dev libtbb-dev libpq-dev libre2-dev libsqlite3-dev
```

Optional: `ccache` (faster rebuilds; used when found) and `clang-tools-21` (only for `scripts/find-symbol.sh`).
Reproducing the paper needs a few more tools, see
[its prerequisites](bench/paper_collapsing_telescopes/README.md#prerequisites).

### Building with CMake

```shell
mkdir cmake-build-release
cd cmake-build-release
cmake -DCMAKE_BUILD_TYPE=Release .. -G Ninja
cmake --build .
```

For debug builds:

```shell
mkdir cmake-build-debug
cd cmake-build-debug
cmake -DCMAKE_BUILD_TYPE=Debug .. -G Ninja
cmake --build .
```

## Benchmark Suite

The `bench/` directory contains comprehensive benchmarking tools.
After successful compilation, you find these executables in `cmake-build-release`:

### `./benchAll`

```bash
benchCE

Usage:  [options] [ce|ssb_sf1|ssb_sf10]

Options:
-m <value>   Execution mode, e.g. CodegenFlat, CodegenFactorized (generate code), CodegenFactorizedPregen (run it);
             all modes in bench/bench.cpp
-w <value>   Number of warmup runs
-r <value>   Number of measured runs
-f <value>   Filter the query name (regex)
-v           Validate each query's result size against its `-- Result size` line
-p           Parallel execution
-b           Bottom inserts
-i           Inline the first element
-c           Cache count(*) aggregates
-n           Naive merging strategy
-h           Index Views: hash-table views instead of copies (deferred expansion)
-l           Telescoping: chain references instead of copies (requires -h)
-k           Collapsing: one bottom-insert list per join key (off without it)
-u           Unchained hash table instead of the chaining one (not together with -k)
-o           Full output: enumerate every result tuple into a count and a checksum instead of counting
-g           No effect (kept for scripts)
-t           Report the f-trees' sizes after the result (never in a timing run)
-s           Silent
--peakMemory Record the peak RSS per pipeline part
--help       Print this help message
```

Used to run the CE and the SSB benchmark.
The executable can be run with the following commands:

You can execute, e.g., the SSB benchmark factorized with scale factor 10, 5 warmup runs and 10 repetitions with caching, bottom-inserts and inlining enabled in parallel as follows:
```shell
./benchAll ssb_sf10 -bcip -w0 -r1 -mCodegenFactorized
make benchAll
./benchAll ssb_sf10 -bcip -w 5 -r 10 -mCodegenFactorizedPregen
```
In the first run, the code is generated.
Then it is compiled and, finally, the pregenerated code is executed in the second run.
Note that the second command executes all queries so far generated, i.e., maybe also queries from previous runs.

<div style="background:#fff3cd; border-left:4px solid #ffc107; padding:10px">
    Note that this expects the data to be set up, e.g. with <code>bench/paper_collapsing_telescopes/setup.sh</code>.
</div>


### `./benchArtificial`
The artificial benchmark runs microbenchmarks on generated data, in different benchmark modes (e.g. `scaleUniform`, `alphaZipf`).

The script has similar options as `benchAll`:

```bash
benchCE

Usage:  [options] [args]

Options:
-m <value>   Execution mode (see bench/artificial/bench.cpp for all modes)
-t <value>   Benchmark type (scaleUniform, alphaZipf, ..., chains)
-w <value>   Number of warmup runs
-r <value>   Number of measured runs
-p           Parallel execution
-b           Bottom inserts
-g           Generate the input tables
-a           Run all micro-benchmarks (including non-paper ones)
-v           Validate the result size (pass it while generating)
-h, -l, -k, -u, -o   Index Views, Telescoping, Collapsing, unchained hash table, full output (as for benchAll)
--kuzu       Generate the bash scripts for the Kuzu runs
--help       Print this help message
```

You can run the uniform queries flat and parallel as follows:
```bash
./benchArtificial -tscaleUniform -mCodegenFlat -w0 -r1 -p -g --kuzu
make benchArtificial
./benchArtificial -tscaleUniform -mCodegenFactorizedPregen -w5 -r10 -p -b 
```

## Reproducing the paper

### Collapsing Telescopes: Factorized Joins That Store per Key, Not per Match
All experiments of this paper run as one script on one machine, and one pipeline audits the results and produces every
number, table and figure input of the paper. Details (phases, systems and their flags, how results are
validated) are in [`bench/paper_collapsing_telescopes/README.md`](bench/paper_collapsing_telescopes/README.md).

```bash
./bench/paper_collapsing_telescopes/setup.sh                            # once per machine: data, cached plans, Umbra image, Shredded Yannakakis
./bench/paper_collapsing_telescopes/run/paper-run.sh <repo> --check     # prerequisites: data, estimates.db, DuckDB, Umbra, compiler
./bench/paper_collapsing_telescopes/run/paper-run.sh <repo>             # the whole run (resumable; about 24 h on a 64-thread Xeon)
python3 bench/paper_collapsing_telescopes/analysis/build.py --run <repo>/sweeps/paper-run-<sha> --out <dir>   # audit + paper outputs
```

To check the paper's numbers without running anything, download the results of the run the paper reports:

```bash
./bench/paper_collapsing_telescopes/download.sh results
python3 bench/paper_collapsing_telescopes/analysis/build.py --run bench/results/paper_collapsing_telescopes --out <dir>
```

### The Data World Is Not Flat: Efficient Factorized Execution for Relational Systems
The version of FactDB for this earlier paper is published at <https://github.com/lehners/FactDB>.

## Testing

The project includes unit tests built with Google Test:

```shell
./tester  # Run all tests
```
In addition, we provide for many benchmarks the option `-v`, which reads the result size from the query.
Then, it compares at the end of each query this value with the computed output.

## Architecture

FactDB uses a modular architecture:

1. **Parser Layer**: SQL string → AST (using Bison/Flex)
2. **Optimization Layer**: AST → Optimized Query Plan (with cost-based decisions)
3. **Code Generation**: Query Plan → Compiled C++ code (JIT compilation)
4. **Execution Layer**: Direct in-memory execution with specialized operators
5. **Result Handling**: Streaming results with performance tracking

### Finding your way in the code generator

A query plan becomes C++ code in three steps:

1. **Derive the f-trees** of the joins: `factDB/algebra/visitors/factorized/FactorizedTreeDeriver.cpp` and `factDB/newftree/FTree.cpp`
2. **Resolve the storage and the cursor of every node**: `factDB/newftree/ir/` (start with `IRLayout.hpp` and `IRCursor.hpp`)
3. **Emit the code**: the f-tree structs in `factDB/newftree/gen/` (start with `GenerateTree.cpp`), the pipelines in `factDB/algebra/visitors/CodegenFactorized.cpp`

The techniques of the paper and where to find them:

| Technique | `benchAll` flags | Where to look |
|---|---|---|
| Index Views | `-h` | `factDB/newftree/gen/GenView.cpp`, `factDB/newftree/gen/GenViewCursor.cpp` |
| Telescoping | `-h -l` | `factDB/newftree/ir/IRChainQuery.hpp`, `factDB/infra/list/ChainList.hpp` |
| Collapsing | `-b -k` | `factDB/newftree/gen/GenSharedLists.cpp`, `finalizeGrouped` in `factDB/infra/ChainingHashTable.hpp` |

The generated code is written to `factDB/gen/query/`. Most lines end with the place in the generator that wrote them,
e.g. `// GenerateTree.cpp(41:80)`, and every f-tree struct contains a drawing of its tree as a graphviz comment.

The steps above describe the generator that is used by default. `factDB/newftree/generator/` contains a second,
visitor-based generator, which only runs if the setting `codegen.factorized.useIRGenerator` is set to false, and some
helper functions that both generators use.

## Dependencies

- **Google Test**: Unit testing framework
- **fmt**: String formatting library
- **Intel TBB**: Multi-threaded execution
- **PostgreSQL libpq**: Database client library
- **Bison/Flex**: SQL parser generation
- **SQLite3**: Embedded database for plan generation

## License

FactDB is licensed under the GNU General Public License, version 3 (see [`LICENSE`](LICENSE)).
`ConcurrentVector.hpp` and `SegmentTable.hpp` in `factDB/infra/list/tbb/` are based on Intel oneTBB and are licensed under
the Apache License, version 2.0 (see the headers of these files).
Some files in `factDB/infra/` and `test/` are adapted from [Umbra](https://umbra-db.com/); their headers name the original authors.

## Use of AI

We used Claude (Anthropic; Opus 5, 5.5, and 5.6, and Sonnet 5) to help rewrite parts of the engine, fix bugs, and accelerate writing benchmark and analysis scripts.
We reviewed and verified all AI-generated code.
