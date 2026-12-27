# Spreadsheet

`ziran/spreadsheet/workbook` holds a workbook: cells with formulas, their looks, sheets,
undo and files. Formulas come from `ziran/formula`, which follows OpenFormula.

- `createWorkbook()` starts an empty document with one sheet.
- `openWorkbook(bytes, name?)` opens `.gnumeric`, `.xlsx`, `.ods` and CSV files. The name
  decides about CSV (`.csv`, `.tsv`, `.tab` and `.txt`), everything else shows in the
  bytes. A file that can't be read throws an `Error` that says why.
- `sheetLayout(sheet, limit)` returns sparse cells, style rectangles, row and
  column spans, defaults and merged areas. It returns `null` if their combined
  record count exceeds the limit. Empty space between records costs no entries.
  `features` flags array formulas, rich text, rules, filters, tables, pivots,
  hidden sheets marked veryHidden, the 1904 date system and defined names
  that a plain cell grid cannot describe. Check chart and object APIs too.
- `fileBytes(name)` returns the document as a `.gnumeric`, `.ods`, `.xlsx` or `.csv` file.
  CSV holds the first sheet. A `null` result means the writer cannot safely
  encode the document. Leave the destination untouched in that case.
- XLSX supports plain sheets, visibility, merges, numbers, text, booleans,
  errors and ordinary A1 formulas. Readers recalculate formulas on open.
  New exports refuse unrepresented features. External XLSX files can retain
  styles, comments and opaque parts when replacing existing numbers, booleans
  or simple inline text with values of the same type. Unedited files keep
  their original bytes. Edited files are repacked with unchanged part contents
  outside the edited values. Structural edits, import omissions, signatures,
  cached formula results and unsupported ZIP metadata prevent replacement.
  Run `python3 tests/xlsx_write.py`
  with openpyxl to check the output independently.
- Existing XLSX pivot reports can save same-type source edits within a fixed
  layout. The writer checks the workbook and table cache links, recalculates
  totals for comparison and updates saved records and numeric bounds. Shared
  items keep their indices. Reports without saved records stay that way.
  Formula sources, changed headers, new categories, inconsistent records,
  unsupported grouping changes and overwritten report values prevent saving.
- After an ODS save and reopen, XLSX export can rebuild local,
  fixed-layout pivot tables retained in Workbook's extension. Export generates
  package relationships, shares matching caches and builds new records from
  current worksheet cells, even when the original cache had no saved records.
  Conversion supports plain sheets with default views and ungrouped fields
  containing text or numbers and blanks. It refuses formula inputs, mixed
  field types, moved or expanded reports, filters, unsupported formatting,
  external sources and unknown pivot markup. It cannot recover an extension
  stripped by another editor. Run `python3 tests/xlsx_pivot.py` for physical
  saves, independent openpyxl reads, native reopens and refusal cases.

```ts
import { createWorkbook } from "ziran/spreadsheet/workbook";

const book = createWorkbook()!;
book.setCell(0, 0, 0, "3.5");
book.setCell(0, 1, 0, "=A1*2");
book.cellValue(0, 1, 0);
// 7
```

Sheets, rows and columns count from zero. `cellText` is what a person typed, `cellDisplay`
what the cell shows and `cellValue` the result, `{ error: "#DIV/0!" }` for an error.

- `editStructure(sheet, start, count, rows, insert)` inserts or deletes rows or columns.
  Formulas, names, conditions, checks, links, charts and filters follow, also when a sheet
  gets another name.
- `snapshot()` and `restore(snapshot)` undo any change. A snapshot shares everything that
  stays the same.
- `copyRange` and `pasteRange` copy cells with their looks, also into another sheet.
- `chart(sheet, index)` returns a chart as data: its axes, plots, series and values. This
  module draws nothing. Stock plots carry high, low and close series, optionally
  preceded by open. Surface plots keep their grid, projection and wireframe
  setting. ODS adds surface attributes that other applications may ignore.
- `getObjects` and `setObjects` read and replace the drawings and controls of a sheet.

## What files keep

The [Gnumeric file format](https://gnome.pages.gitlab.gnome.org/gnumeric/manual/sect-files-overview.html)
uses gzip-compressed XML. The reader also accepts plain XML. The writer uses the
v10 namespace and omits the Gnumeric application version. Older files with
private elements can still be read. A `.gnumeric` save returns `null` when
it would need private data to preserve live pivots, Excel tables, visual rules,
advanced filters, stock or surface plots, or a cached answer to an unsupported
formula. Keep the original file and pending changes when that happens.

A document keeps what this module doesn't use itself. Conditions, checks, pictures and
drawings go back into a `.gnumeric` or `.ods` file as they came. A formula that nobody can
read keeps its text. A function that is known but not ready keeps the result from the file
until a cell that it reads changes, and gives `#UNSUPPORTED!` from then on.

When importing Excel pivot tables, Workbook saves the table and cache definitions,
linked cache records and current result range in a sheet extension in
`.ods` files. Other editors may discard this extension. CSV contains only cells.

Editing a local source range updates the existing pivot layout and dependent
formulas, including `GETPIVOTDATA`. Workbook uses the current worksheet values
and keeps the original Excel cache XML intact. It handles selected report items,
grouped months, subtotals and multiple measures. The source and refreshed results
survive a save and reopen. New detail items can grow into free cells beside an
existing sibling group on either axis, including reports with several label rows
or columns. The growing axis cannot contain measures. Matching custom subtotals
aggregate the source records once. Different explicit functions intersect in a
blank cell. The importer also reads Calc's ordered field subtotals when the axis
entries are marked `default`. Collisions, unsupported layouts,
external or incomplete data and unsupported calculations raise `pivotTable` in
`importOmissions()`. Check that warning before relying on saved totals.

Excel table references in cells and defined names become ordinary references to
worksheet ranges. Headers, data, totals, current rows and contiguous column spans
track adjacent edits and pastes. ODS files keep table bounds, labels,
style names, stripe options and selectors in a Workbook extension. Other editors
may drop the extension. Workbook restores selectors only when they still match
the saved range formulas. It renders theme-based fills and emphasis for the
built-in Light, Medium and Dark families. The `table` import warning remains
because individual presets, borders and custom style definitions are incomplete.
`tests/tables.py` checks ODS round trips and unsafe Gnumeric saves.

`cellStyle` exposes conditional fills, normalized bar endpoints, icon set and index,
and whether to hide the value. Numeric, min/max, percent, percentile and formula thresholds
follow edits. ODS saves retain these rules in a Workbook extension
that other editors may drop. Unsupported Excel rules still raise import warnings.
Grouped dates, calendar periods, averages, icon and color filters use Workbook
extensions in ODS. Relative periods require the host clock. Long filter lists and mixed blank selections use native ODS conditions. Nested drawing groups are flattened. Linked pictures resolve
only inside the package. Excel rotations and reflections of rectangular PNG and
JPEG pictures use self-contained SVG in Gnumeric and ODS. The original compressed
pixels stay intact. The transformed picture is a single graphic after conversion.
External links, unsupported transforms, newer chart kinds
and unsupported filter criteria still raise warnings. OpenDocument has
no place for some looks of `.gnumeric` files, such as a distributed alignment.

A document holds up to 16,777,216 rows, 16,384 columns and 16,777,216 cells. Its texts
take up to 1 GiB, and an unpacked file up to 512 MiB. The texts that formulas give take up
to 256 MiB together. A result beyond that is `#MEMORY!`, and the formula stays.

## In C

`workbook.h` is the same module in plain C99 without the ZX runtime. `tests/run.py` builds
it with the system compiler and its sanitizers. The tests calculate, undo, save, damage and
open documents, among them files made to use up memory. `tests/values.py` runs the same
cases and documents on ZX, as native code and in Chromium and compares every result.

`python3 tests/pivots.py` checks the exported XML, lookups and omission warnings.
`/usr/bin/python3 tests/pivot_reference.py` uses LibreOffice Calc with Python UNO
to create and refresh a synthetic XLSX pivot. It checks simultaneous row and
column growth, subtotal conflicts, blocked edits and undo, then compares the
full report after both Calc and Gnumeric (`ssconvert`) reopen the same ODS file.
`python3 tests/pivot_reopen.py --engine zx --engine native --engine web` runs the
public editor API on the same synthetic pivot reports. See the [pivot benchmarks](tests/benchmarks/README.md)
for timings and the command to reproduce them.

All documents in `tests` are made up.

A C host can supply `WorkbookHost.last_value` and call `workbook_refresh` when
its tags change. The provider belongs to that host and does not travel with
the file. The ZX editor supplies no feed. `ATL_LAST` then returns `#N/A`.
Run `python3 tests/run.py feed` to check updates and reopening with and without
a provider in both writable formats.
