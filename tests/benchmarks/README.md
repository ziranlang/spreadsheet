# Workbook pivot round trips

Run `python3 tests/benchmarks/run_pivots.py` in the Spreadsheet repository. It
builds the current C99 engine at `-O2` and generates synthetic XLSX documents with
`tests/pivots.py`. Ordered and reversed contain two tables. Reversed also has
linked cache records. Grouped has a page filter, grouped months, subtotals and two
measures. The larger case repeats the four source rows 1,024 times for the first
table, keeping the second table and the number of displayed categories fixed.

The table shows median process CPU times in microseconds from 31 measured runs per
row after one warm-up, on Linux x86-64 with GCC 14.2.0, Spreadsheet `edf82bb` and
Formula `d4efa60`. Import and reopen include reading formula results. Save includes
compression. Result edit averages 100 changes to a displayed cell with a dependent
formula check. Source edit averages 100 changes to the underlying sales amount
(10 for the larger case), checking the detail and grand total through `GETPIVOTDATA`
after each change. File I/O, process startup and compilation are outside the timed
sections. These measurements cover the engine with a fixed layout. They do not
measure editor latency or scaling with the number of categories.

| Input | Output | Import XLSX | Save | Reopen | Result edit | Source edit | Output bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordered | Gnumeric | 127 | 59 | 179 | 1.32 | 2.42 | 2652 |
| Ordered | ODS | 129 | 231 | 398 | 1.33 | 2.44 | 6696 |
| Reversed | Gnumeric | 128 | 72 | 187 | 1.26 | 2.35 | 2810 |
| Reversed | ODS | 135 | 227 | 401 | 1.34 | 2.50 | 6834 |
| Grouped | Gnumeric | 85 | 48 | 131 | 1.35 | 2.49 | 2558 |
| Grouped | ODS | 79 | 185 | 307 | 1.23 | 2.44 | 6681 |
| 4,096 rows | Gnumeric | 9834 | 2845 | 9996 | 1.30 | 300.4 | 86832 |
| 4,096 rows | ODS | 10220 | 10885 | 20662 | 1.39 | 345.8 | 50646 |
