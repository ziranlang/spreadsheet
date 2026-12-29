# Workbook pivot round trips

Run `python3 tests/benchmarks/run_pivots.py` in the Spreadsheet repository. It
builds the current C99 engine at `-O2` and generates synthetic XLSX documents with
`tests/pivots.py`. Ordered and reversed contain two tables. Reversed also has
linked cache records. Grouped has a page filter, grouped months, subtotals and two
measures. The larger case repeats the four source rows 1,024 times for the first
table, keeping the second table and the number of displayed categories fixed.

The current benchmark measures ODS. Earlier Gnumeric results below used private pivot extensions that the writer no longer emits.

The table shows median process CPU times in microseconds from 31 measured runs per
row after one warm-up, on Linux x86-64 with GCC 14.2.0, Spreadsheet `668fcf0` and
Formula `ca2c6af`. Import and reopen include reading formula results. Save includes
compression. Result edit averages 100 changes to a displayed cell with a dependent
formula check. Source edit averages 100 changes to the underlying sales amount
(10 for the larger case), checking the detail and grand total through `GETPIVOTDATA`
after each change. File I/O, process startup and compilation are outside the timed
sections. These measurements cover the engine with a fixed layout. They do not
measure editor latency or scaling with the number of categories.

| Input | Output | Import XLSX | Save | Reopen | Result edit | Source edit | Output bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordered | Gnumeric | 115 | 55 | 157 | 1.21 | 2.28 | 2676 |
| Ordered | ODS | 115 | 207 | 347 | 1.19 | 2.28 | 6848 |
| Reversed | Gnumeric | 115 | 53 | 158 | 1.16 | 2.23 | 2834 |
| Reversed | ODS | 119 | 203 | 354 | 1.22 | 2.30 | 6982 |
| Grouped | Gnumeric | 73 | 42 | 117 | 1.17 | 2.41 | 2587 |
| Grouped | ODS | 78 | 177 | 296 | 1.23 | 2.50 | 6837 |
| 4,096 rows | Gnumeric | 8312 | 2721 | 8788 | 1.22 | 339.6 | 86883 |
| 4,096 rows | ODS | 8217 | 9244 | 17250 | 1.23 | 344.3 | 50813 |

## ODS paragraph reader

Run `python3 tests/benchmarks/paragraph.py` from the module root. GCC `-O2`,
Linux x86-64, median process CPU µs per paragraph over 11 batches of 1,000
following one warm-up batch. Each parse allocates and frees the XML reader's
buffers and checks the full `A` + spaces + `B` output including its terminator.
These single `text:s` runs isolate expansion, excluding ZIP and workbook loading.

| Spaces | f90819f | Bulk fill | Speedup |
| ---: | ---: | ---: | ---: |
| 2 | 0.833 | 0.556 | 1.50× |
| 4,096 | 23.127 | 0.935 | 24.74× |
| 32,765 | 180.959 | 1.089 | 166.17× |
