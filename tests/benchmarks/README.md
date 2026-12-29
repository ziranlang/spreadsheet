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

## Refreshing many pivot categories

The first comparison used `tests/benchmarks/pivot_categories.py` at `b569a05`.
It compiled `pivot_refresh.c` from `48818f14365ecc6439ddd3aa0b4d244d6ca96096`
and `b569a05` against the same GCC `-O2` objects. Each XLSX fixture has
8,192 source rows, mixed-case accented labels, and cache entries in reverse
order. Every edit checks each category and the grand total. The driver also
checks adding a category, matching it with different casing and undoing both edits.

Each row gives median CPU time per sales edit in microseconds on Linux x86-64.
The two executables run in forward and reverse order. Each launch drops its
first sample and keeps five, or 29 for the smallest case. Opening, result
checks and undo are outside the timed interval.

| Categories | Before (µs) | Indexed (µs) | Speedup |
| ---: | ---: | ---: | ---: |
| 4 | 1,456.5 | 1,448 | 1.01× |
| 64 | 14,740.5 | 3,855 | 3.82× |
| 512 | 108,093 | 5,218.5 | 20.71× |
| 2,048 | 414,391.5 | 6,418 | 64.57× |

## Nested groups and subtotals

Run `python3 tests/benchmarks/pivot_categories.py` in the Spreadsheet repository.
The current comparison measures both flat and nested reports against `b569a05`.
The nested fixtures distribute 8,192 sales across two row fields. Each edit checks
both sum and count in every detail row, each parent subtotal and the grand total.
Each launch also inserts a new child, checks the shifted totals and restores the
original layout using undo. These checks run outside the timed section.

Median CPU time per edit in microseconds on Linux x86-64 with GCC 14.2 `-O2`.
Both executables run twice in opposite orders. After one warm-up per launch,
the two smallest layouts have 78 samples each and the larger layouts have 18.

| Groups | Children per group | Before (µs) | Indexed (µs) | Speedup |
| ---: | ---: | ---: | ---: | ---: |
| 2 | 4 | 660 | 630.5 | 1.05× |
| 8 | 8 | 1,299 | 818 | 1.59× |
| 64 | 8 | 4,298.5 | 1,056.5 | 4.07× |
| 8 | 256 | 14,570.5 | 1,228.5 | 11.86× |
| 256 | 8 | 14,280 | 1,271 | 11.24× |

The four single-field controls ranged from 0.99× to 1.01× in this run.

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

## Mixed XLSX open and edited save

The original run used `python3 tests/benchmarks/mixed.py` at `f4d67ae`.
The two-sheet openpyxl fixture has 400 data rows, styled decimal prices, integers,
formulas, booleans, accented names, XML entities and multiline notes. The test
changes A201, checks 400 names, totals and flags before editing and after reopening,
and compares every uncompressed part against the input with only the expected
text and whitespace attribute changed. All 96 saves must match byte for byte.

GCC 14.2 `-O2`, Linux x86-64, Formula `42299ab`, ZIP `0c1487a`. Both executables
link identical engine objects except for `xml.c`. Two baseline/current/current/baseline
cycles give 44 measured samples per version after one warm-up per process. Median
CPU time excludes checks, editing, file I/O and reopening. Timing separate runs was
noisy, so use the interleaved comparison.

| Operation | 59a7717 µs | Direct end-tag matching and scalar reads µs | Speedup |
| --- | ---: | ---: | ---: |
| Open | 3277.5 | 2774.0 | 1.18× |
| Edited save including compression | 2876.5 | 2510.0 | 1.15× |

The 20,109-byte output had SHA-256 `4987b626ebef70257b9da490e0c7b26c70c3347ad371507f70b1aca2e07339f4` for both versions.

### Mixed XLSX phase profile

The original `mixed.py` comparison used GNU ld and Git history.
The same fixture now runs at 400 and 4,000 data rows (2,400 and 24,000 data
cells). The baseline uses `f4d67ae:xml.c`. Both builds share all other objects,
including Formula `42299ab` and ZIP `0c1487a`. The interleaving, warm-up and
44 samples per version above apply separately to each size. GNU ld wraps
`workbook_read_xlsx`, `ziran_zip_read` and `ziran_zip_add` at partial link time.
The table gives independently computed process CPU medians in microseconds.
Timer overhead is included and phase medians need not sum to total medians.

| Phase | 400 before | 400 after | 4,000 before | 4,000 after |
| --- | ---: | ---: | ---: | ---: |
| Open total | 1917 | 1809.5 | 18055 | 16888.5 |
| ZIP reads on open | 358 | 362 | 2858.5 | 2856.5 |
| XLSX reader excluding ZIP reads | 1529.5 | 1418 | 14538.5 | 13482 |
| Other open work | 20 | 21.5 | 657.5 | 534 |
| Edited save total | 1815.5 | 1707.5 | 15068.5 | 13993 |
| ZIP reads on save | 367.5 | 367 | 3085 | 3027 |
| Worksheet patch and other save work | 477.5 | 389.5 | 4990 | 4249.5 |
| ZIP additions including compression | 955 | 953.5 | 6768 | 6713 |

The XLSX reader accounted for about 80% of baseline open time and sped up
1.08× at both sizes. The shared XML reader now reuses scanned name lengths,
reserves stack space once per name and handles ordinary ASCII directly.
ZIP additions still dominate save. The residual save phase includes validation
and archive assembly. This measures one edited inline string in a preserved
package, excluding disk I/O, recalculation checks and independent reopening.
It does not measure a fresh export, shared strings or other workbook layouts.

All 96 saves per size matched. The 400-row hash is unchanged from above.
The 151,721-byte 4,000-row output had SHA-256
`a0866aae329adb42b93b8cb069bf033a05de25ef058b51927e298dba8a925164`.
Besides comparing every part, openpyxl reopens each distinct output and checks
all data rows, formula text, boolean types, price formats and the Notes sheet.
The C engine checks the computed totals. `ZIRAN_BUILD_JOBS=1 python3 tests/run.py xml`
adds ten strict Expat comparisons for names, whitespace and invalid input.

### Mixed XLSX reader follow-up

`taskset -c 31 python3 tests/benchmarks/mixed.py` now compares `024ceaf:xml.c`
with the current reader. Choose an available logical CPU. The same 44-sample
protocol and files above gave these median process CPU times in µs. Formula
was `8b45675`. Both executables linked one common object containing ZIP
(the checkout at `7dce2b1` had concurrent deflate work). Absolute compression
times may differ when repeating this run. The reader phase excludes ZIP reads.

| Phase | 400 before | 400 after | 4,000 before | 4,000 after |
| --- | ---: | ---: | ---: | ---: |
| Open | 1580.5 | 1513 | 14894.5 | 14012 |
| XLSX reader excluding ZIP reads | 1403.5 | 1336 | 13515 | 12511 |
| Edited save | 1288 | 1197.5 | 10495.5 | 9639.5 |
| Worksheet patch and other save work | 405.5 | 316 | 4354 | 3463.5 |

Parsing accounted for 91% of open time at 4,000 rows. Directly storing bare
one-letter tags and simple attributes and retaining scratch space for empty
formula results improved parsing 1.08× and patching 1.26× at that size.
All 96 outputs per size retained the hashes above. Sheets using prefixed
tags or extensive rich text may see smaller gains. Compression remains the
largest save phase. `ZIRAN_BUILD_JOBS=1 python3 tests/xlsx_text.py` compares
six inline and scalar strings split by comments, CDATA and entities with
openpyxl, then checks a neighboring edit and an empty formula cache.

### Shared strings and fresh XLSX export

Run `python3 tests/benchmarks/strings.py` with Git history, GNU ld and openpyxl.
An independently assembled shared-string table contains 478 or 4,078 distinct
strings across 2,000 or 20,000 cells. Orders combine unique IDs, repeated
products, accents, XML markup, line breaks and padded text. Both engines read
the same package and separately save newly populated Orders sheets as inline
strings. Setup, checks, disk I/O and workbook destruction are outside the timers.

Median process CPU microseconds on Linux x86-64, `cc -std=c99 -O2`, Formula
`42299ab`, ZIP `af784f6`. Both native builds share objects except `xlsx.c` and
`xlsx_write.c` from `0401a3e` versus current. Three baseline/current/current/baseline
cycles give 42 samples per build per size after one warm-up per process. Normal
openpyxl 3.1.5 runs follow with seven samples after one warm-up. Its workbook
model and package metadata differ, so compare equivalent cell values and sheets,
not byte sizes or per-phase costs across engines. Host load varied between runs.

| Operation | 400 before | 400 after | 400 openpyxl | 4,000 before | 4,000 after | 4,000 openpyxl |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Shared open | 911.5 | 867 | 11835 | 13099.5 | 12907 | 105376 |
| ZIP read | 303.5 | 305.5 | — | 2608 | 2657.5 | — |
| XLSX parse excluding ZIP reads | 588 | 544 | — | 7701.5 | 7378 | — |
| Fresh save | 1308 | 1154.5 | 8694 | 17180 | 14984 | 82316 |
| ZIP additions | 980.5 | 994.5 | — | 10814.5 | 10786.5 | — |
| Remaining serialization | 319 | 158.5 | — | 6301 | 4689.5 | — |

The reader collects reference, type and style together. Parsing improved 1.08×
and 1.04×. Reusing row digits and scanning plain ASCII once improved non-ZIP
serialization 2.01× and 1.34×. Fresh save improved 1.13× and 1.15×. ZIP additions
remain the largest export cost. Compression and wire format are unchanged.
Opening includes setup outside the reader. Phase medians are independent.

All 96 native saves per size matched byte for byte. Both readers checked every
cell of the shared input and fresh native output. The benchmark also checks ZIP
integrity and inline cell counts. Output SHA-256 values were
`192d2ca9e39c1ff01633b300123bf4dcdd29d670ca386dc81f231d4a76ef3c44`
(11,836 bytes) and `91729eeec7ae929a8f6d335ac4e9308c7f77fd9737cd1f12de158ac3701f90cf`
(101,852 bytes). These are text-only sheets. The measurements exclude editing
shared strings in foreign packages, rich formatting and formula evaluation.

### Building sectioned reports

`python3 tests/benchmarks/construction.py` builds a report with one merged A:D
heading and a two-cell detail row per section. Median process CPU µs from eight
samples per build after one warm-up per process, baseline/current/current/baseline,
Linux `cc -std=c99 -O2`. Only `document.c` differs from `8cb0b40` in the paired
builds. Construction includes population and merges, excluding checks and export.

| Sections | Construction before → after | Merge phase before → after | Merge speedup |
| ---: | ---: | ---: | ---: |
| 1,000 | 1453.5 → 1450 | 252 → 52 | 4.85× |
| 5,000 | 11397 → 6044.5 | 5583 → 261 | 21.39× |
| 15,000 | 70120 → 18971.5 | 50834 → 1378.5 | 36.88× |

The sorted row index excludes merges too early or late to overlap. In-order
appends beyond the last start row need no binary search. Tall merges can widen
the search and inserting out of order can still move many entries. Every trial
checks heading and detail lookups. Warm-up XLSX exports match byte for byte and
Python checks each range, label and amount in worksheet XML. Separate cases
exercise insertion within a merge, deletion, undo, overlap, unmerge, clearing
covered values and refusal to merge across an array formula.

### Defined price names

`python3 tests/benchmarks/names.py` compares `document.c` and `links.c` with
`6f84c84` using the construction protocol above. Each trial defines shuffled
prices, fills one formula per price in numeric order and reads every result.
Times are median process CPU µs. Phase medians need not sum to total medians.

| Names | Define before → after | Populate | First calculation | Total | Total speedup |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 270.5 → 160 | 119 → 113 | 539 → 104 | 925.5 → 373.5 | 2.48× |
| 500 | 3741.5 → 835.5 | 499 → 534 | 10983.5 → 597.5 | 15237.5 → 1987 | 7.67× |
| 2,000 | 44964.5 → 3387 | 1975 → 2009 | 154052.5 → 2493.5 | 200627.5 → 7931.5 | 25.30× |

Outside timing, warm-up ODS files match byte for byte. Python checks the XML
for definition order, expressions, formulas and cached values. The engine
reopens and recalculates each file. Separate checks cover duplicate imports,
local and global precedence, signed input, case and accent handling, deletion,
sheet copying and undo. The sorted index costs one key per name plus spare
capacity. Out-of-order inserts can still shift a long suffix, and deleting a sheet
requires rebuilding the index on the next lookup.

`python3 tests/benchmarks/names.py update` starts timing after reading the
initial values. It increments each price once, then checks all results again.
The baseline `2013527` already has indexed lookup. The first update invalidates
links and marks formulas dirty. Further name edits can skip scanning cells until
evaluation builds links again. The same ODS checks use the updated prices.

| Names | Update µs before → after | Recalculate µs | Total µs | Total speedup |
| ---: | ---: | ---: | ---: | ---: |
| 100 | 194 → 109.5 | 88 → 83 | 285 → 195.5 | 1.46× |
| 500 | 1437.5 → 582 | 534 → 528.5 | 1981 → 1108 | 1.79× |
| 2,000 | 15297.5 → 2550.5 | 2821 → 2496 | 18096.5 → 4999 | 3.62× |
| 5,000 | 97842.5 → 6993 | 9422 → 7688.5 | 107618.5 → 15049 | 7.15× |

Reading a formula after every price change still requires rebuilding links.
A separate regression redirects a name between cells, then edits the new source
and verifies the dependent formula changes again.

`python3 tests/benchmarks/names.py prune-original` adds one obsolete definition
per price before timing. It removes those definitions in numeric order and
recalculates all retained prices. `prune` runs the same comparison against
`cddc1d3`, where repeated deletion regressed because every lookup after deletion
sorted all remaining keys. Each column below is a separate paired run, including
recalculation, in median CPU µs. The two baselines share the same current code.

| Removed / retained | Original `6f84c84` → current | Indexed `cddc1d3` → current |
| ---: | ---: | ---: |
| 100 / 100 | 694 → 158 | 3028.5 → 179 |
| 250 / 250 | 3900 → 450.5 | 24332.5 → 647.5 |
| 500 / 500 | 15390 → 958.5 | 96500 → 1134 |

At 500 removals, deletion alone fell from 4649.5 to 408 µs against the original
and from 95529 to 481 µs against the intermediate index. The index now moves
the affected suffix and repairs the swapped entry, preserving duplicate order.
Removing many keys can still move a quadratic number of bytes. Both runs
verify that only the expected definitions remain in the saved ODS.

### Tall labels and insertion order

`python3 tests/benchmarks/merge_order.py` compares `document.c` from `9e59023`
with the current implementation using the same headers, consumers, compiler
and eight-sample construction protocol above. Each sheet has a B:E heading
and a numeric detail row per section. Shuffled order uses a coprime stride of
7919. Tall adds a single column A label spanning the entire ordered report.
Times in median process CPU µs include merging and checking one hit and one
miss per heading, plus one label lookup per section for tall. Population,
export, reload and XML checks are outside timing. Medians are independent.

| Order | Sections | Merge before → after | Lookup before → after | Total before → after |
| --- | ---: | ---: | ---: | ---: |
| Ordered | 1,000 | 51.5 → 50.5 | 66.5 → 46.5 | 118 → 96.5 |
| Ordered | 10,000 | 784 → 760 | 706 → 597.5 | 1480.5 → 1396.5 |
| Ordered | 25,000 | 1350 → 1574.5 | 1756.5 → 1541 | 3131 → 3134 |
| Tall | 1,000 | 175.5 → 69.5 | 332.5 → 52.5 | 507.5 → 117.5 |
| Tall | 10,000 | 12846 → 810 | 21391.5 → 635.5 | 34844.5 → 1462 |
| Reverse | 1,000 | 91 → 65.5 | 51.5 → 50.5 | 143 → 118 |
| Reverse | 10,000 | 5141 → 928.5 | 685.5 → 616 | 5828.5 → 1529 |
| Reverse | 25,000 | 30379.5 → 3168.5 | 1787 → 1683.5 | 32171.5 → 4925 |
| Shuffled | 1,000 | 122 → 127.5 | 67 → 59 | 191 → 184.5 |
| Shuffled | 10,000 | 5169 → 3260.5 | 735.5 → 640.5 | 5886.5 → 3911 |
| Shuffled | 25,000 | 21193 → 8707 | 1768 → 1620 | 22971 → 10323.5 |

Every pair produced identical XLSX bytes. Python verifies every merge reference,
label and amount in worksheet XML. The C driver reopens and queries each sheet.
It also round-trips 647 ranges through XLSX, ODS and Gnumeric, including equal
start rows and two equally tall labels. Cases cover overlap rejection, row edits,
copy/paste, undo, emptying and repopulating a shared list. `tests/layout.ts`
checks the ZX layout order for 300 reverse-inserted ranges.

The tallest range is checked separately when it alone can reach a query.
Blocks of up to 128 ranges bound data movement and skip groups ending too early.
Several tall ranges can still widen the search. Early insertions update later
block offsets, and sequential export now resolves logical positions by block.
Ordered insertion at 25,000 and shuffled insertion at 1,000 cost more in this
run. Timings exclude export and do not establish an end-to-end file speedup.

### Ordered append follow-up

`python3 tests/benchmarks/merge_order.py` now builds three versions of
`document.c` together. Each cell below gives median CPU µs for flat `9e59023`,
initial blocks `1ed8ae7` and the append fix, in that order. Each rotation runs
forward and backward, giving six invocations per version, each with one warm-up
and four measured trials. All 11 cases check identical XLSX bytes across the
three builds, XML contents and reopened range lookups as above.

| Order | Sections | Merge | Lookup | Combined |
| --- | ---: | ---: | ---: | ---: |
| Ordered | 1,000 | 57.5 / 56.5 / 31 | 63 / 53 / 54.5 | 121 / 112.5 / 86.5 |
| Ordered | 10,000 | 542 / 604 / 306 | 708 / 589 / 566 | 1261.5 / 1199 / 885 |
| Ordered | 25,000 | 1763 / 1659 / 1141.5 | 1804.5 / 1611.5 / 1601 | 3568.5 / 3249.5 / 2741 |
| Tall | 10,000 | 13909.5 / 921 / 619.5 | 23073 / 630.5 / 634.5 | 37570 / 1532.5 / 1253 |
| Reverse | 25,000 | 30158 / 2775 / 2512 | 1770.5 / 1606 / 1620 | 31931.5 / 4413 / 4080.5 |
| Shuffled | 25,000 | 25187 / 11901.5 / 10823 | 1898 / 1679 / 1663 | 27040 / 13661.5 / 12594.5 |

The earlier 17% ordered penalty varied across runs. In this comparison the
initial blocks were already faster than flat at 25,000 but slower at 10,000.
The fix beat both at all three ordered sizes. It appends directly to a non-full
tail, preserves the bottom of an unchanged full block and skips a second cell
scan when only the heading is populated. Ranges containing other values still
need clearing. The benchmark does not time file I/O or dense-range clearing.
Transition cases exercise the 128th, 129th, 256th and 257th entries, later
insertion with equal starts, tall block ends, snapshot restoration and refusing
an array overlap without clearing earlier cells.

### Structural reference edits

The original `edit_cost.py` run compared `document.c` with `f1ad852`
using the construction harness. Each line has three inputs and a formula such
as `=$A$2+B3+SUM($C3:D3)`. The measured edits insert two rows before row 2
and a column before A, then delete the inserted column and rows. Verification,
recalculation and export are outside timing. Medians in process CPU µs from
eight trials per version, one warm-up per process, `cc -std=c99 -O2`.

| Formulas | Insert before → after | Delete before → after | Combined before → after |
| ---: | ---: | ---: | ---: |
| 500 | 608 → 433 | 607.5 → 429.5 | 1216.5 → 862.5 |
| 5,000 | 7169 → 4713.5 | 6888 → 4805.5 | 14057 → 9617.5 |

Formulas at their original position reuse the parsed tree for rewriting.
Relocated copies still require parsing their current spelling. The driver
checks formula text and values before edits, after insertion, after deletion
and after XLSX reload with recalculation. Both builds produce identical XLSX
bytes. Python checks every formula in XML and Gnumeric `ssconvert --recalc`
checks every input and result in the exported rectangle. This timing uses
valid in-grid references whose outputs must agree across revisions.

The ordered merge control uses 16 samples per build with rotation and the same
XLSX checks as `merge_order.py`. This change does not edit merge handling.
Small timing differences can reflect system load and code layout.

| Ordered sections | Merge before → after | Lookup before → after | Combined before → after |
| ---: | ---: | ---: | ---: |
| 10,000 | 330.5 → 339 | 626.5 → 584 | 965 → 949.5 |
| 25,000 | 1461 → 1079.5 | 1738.5 → 1634 | 3339.5 → 2697 |

`/usr/bin/python3 tests/reference_edits.py | cmp - tests/cases/reference_edits.txt`
reproduces the independent Calc fixture with UNO. Twelve scenarios compare
96 formula texts and 96 calculated values, including copies, mixed anchors,
range boundaries and cross-sheet references. The XFD insertion case previously
returned `#REF!` instead of 16380. `tests/cases/reference_edges.txt` separately
checks the editor's 16,777,216-row grid, reversed and whole-column ranges,
open ends, undo, ODS reload and deletion semantics. Calc has a shorter grid
and its handling of deleted additive operands and some open ranges differs
from the editor's documented rules. `ZIRAN_BUILD_JOBS=1 python3 tests/run.py steps`
runs both fixtures without requiring Calc at test time.

### Repeated edits to copied formulas

`taskset -c 31 python3 tests/benchmarks/edit_cost.py` compares `document.c`
against `7a1c4c1` on one logical CPU. Choose an available CPU on other hosts.
The same edits run on independently entered formulas and on a column filled
from E3 using copy and paste. Each version runs four times in rotating order,
with one warm-up and four measured trials per process. The table gives medians
of 16 process CPU times in µs. Combined times are measured per trial before
taking the median. Both versions and both entry methods produced identical
XLSX bytes at each size. XML inspection and Gnumeric recalculation checked all
5,500 rows per entry method outside timing.

| Entry and rows | Insert before → after | Delete before → after | Combined before → after |
| --- | ---: | ---: | ---: |
| Copied 500 | 632 → 161 | 551.5 → 158.5 | 1217.5 → 320.5 |
| Copied 5,000 | 6536 → 1838 | 5656.5 → 1915.5 | 12249.5 → 3774.5 |
| Typed 500 | 498.5 → 500.5 | 488.5 → 494 | 1013.5 → 1019.5 |
| Typed 5,000 | 5507.5 → 5707.5 | 5975 → 5626 | 11643 → 11114.5 |

Edits to copied formulas were 3.80× and 3.25× faster. The typed controls
stayed within 5%. Ordered merge and lookup totals went from 904.5 to 895.5 µs
for 10,000 sections and from 2378 to 2332.5 µs for 25,000 sections.
Small differences varied between runs. Reuse applies to copies down or across
when the origin and all reference endpoints move together. The benchmark
uses one filled column. Interleaved fills may displace each other from the
single saved entry. Edits that clip ranges still rewrite them individually.

## Workbook package lookup

Run `python3 -B tests/benchmarks/parts.py` with openpyxl. The Linux C99
benchmark compares `1204766:files.c` and the working reader against the same
ZIP and workbook objects. The part lookup column includes parsing the directory,
index construction, one mixed-case hit and one missing relationship per sheet,
and package cleanup. Whole open separately times `workbook_open` for an openpyxl
workbook with one number per sheet. Every value is checked after timing.
The table shows median CPU microseconds across 36 observations per reader and
size, alternating process order and dropping one warm-up per process.

| Sheets | Package before | Package after | Whole open before | Whole open after |
| ---: | ---: | ---: | ---: | ---: |
| 2 | 2 | 2 | 102 | 101 |
| 64 | 76 | 18.5 | 1,290.5 | 1,257.5 |
| 256 | 920.5 | 55.5 | 5,576 | 4,857 |

The SDK ZIP reader supplies validated entries in archive order. Its exact-name
index cannot apply workbook ASCII folding. [libzip 1.11.4](https://github.com/nih-at/libzip/blob/v1.11.4/lib/zip_name_locate.c)
(BSD-3-Clause) scans entries in case-insensitive mode. We reused the workbook's
existing probing approach from `ods_looks.c` with a 4 KiB table per open package.
No additional library is needed. The 1,024-entry fixture checks every media
payload, first-match behavior for case aliases, one optional leading slash,
missing parts and non-ASCII distinctions. The large lookup speedup applies to
the package phase. XML parsing, decompression and workbook construction remain
part of whole open.

## Saving imported XLSX files with many parts

Run `python3 -B tests/benchmarks/parts.py --save` with openpyxl. The two
executables share all objects except `xlsx_write.c` (baseline `c251753`).
Each workbook has one numeric cell per sheet and enough small media files to
reach the stated part count. The test changes A1 on the last sheet and times
`workbook_save` including decompression, CRC checks and compression. It compares
the saved archives byte for byte across processes, checks every uncompressed
part against the expected edit and reads every cell back with openpyxl.

Median CPU microseconds across 18 measured saves per version, excluding one
warm-up per process, in baseline/current/current/baseline order. Linux x86-64,
GCC 14.2 `-O2`, ZIP `827f470`, Formula `8b45675`.

| Sheets | Parts | Before | After | Speedup |
| ---: | ---: | ---: | ---: | ---: |
| 2 | 10 | 238 | 223.5 | 1.06× |
| 2 | 1,024 | 19,087 | 2,536.5 | 7.53× |
| 256 | 1,024 | 18,646.5 | 5,113.5 | 3.65× |

The writer uses the ZIP reader's exact-name index once per sheet and pivot
target. Sorting part names with the existing formula comparator preserves the
writer's Unicode alias checks. The reader's ASCII-only lookup would miss those
aliases. The archive stays in its original order.
