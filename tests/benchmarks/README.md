# Workbook pivot round trips

Run `python3 tests/benchmarks/run_pivots.py` in the Spreadsheet repository. It
builds the current C99 engine at `-O2` and generates the same synthetic inputs as
`tests/pivots.py`. Ordered and reversed contain two tables. Reversed also has
linked cache records. Grouped has a page filter, grouped months, subtotals and two
measures. The inputs are small and measure the cost of an individual operation.

The results below are median process CPU times in microseconds from 31 measured
runs per row after one warm-up, on Linux x86-64 with GCC 14.2.0, Spreadsheet
`b6ad5e8` and Formula `a510782`. Import and reopen include reading the indicated
formula results. Save includes compression. Edit averages 100 alternating changes
to a result cell and checks the dependent formula after each change. File I/O,
process startup and compilation are outside the timed sections.

| Input | Output | Import XLSX | Save | Reopen | Edit | Output bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Ordered | Gnumeric | 202 | 97 | 273 | 2.06 | 2652 |
| Ordered | ODS | 166 | 271 | 462 | 1.64 | 6696 |
| Reversed | Gnumeric | 152 | 80 | 226 | 1.44 | 2810 |
| Reversed | ODS | 179 | 282 | 524 | 1.84 | 6834 |
| Grouped | Gnumeric | 104 | 58 | 166 | 1.78 | 2558 |
| Grouped | ODS | 110 | 245 | 423 | 1.71 | 6681 |
