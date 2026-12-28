# Static inputs

`table_rows.tsv`: the exact row count of every CE base table, written by `table_rows.py` from the cardinality cache
`factDB/gen/estimates.db` (table `Estimates`, the entries `SELECT count(*) FROM <t> <alias> WHERE 1=1;`). It does not
depend on any run. `queries.py` sums it per query into the input rows, which decide the shrinking/expanding split.
