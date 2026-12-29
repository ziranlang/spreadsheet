# Changelog

## Unreleased

- Speed up pivot table edits with many categories, nested groups and subtotals.
- Preserve XLSX export after pasting unformatted cells into a plain sheet.
- Speed up edits to copied formulas and preserve ranges at sheet edges.
- Speed up creating, updating and calculating workbooks with many defined names.
- Speed up merging headings in any order and keep them discoverable after row insertion.
- Speed up opening and saving XLSX files with many sheets or media parts, including edited pivot tables.

- Keep Excel text escapes within rich-text runs and preserve outer whitespace when editing inline strings, including explicit default spacing.
- Preserve spaces after tabs in ODS cells and open long runs of spaces faster.

- Render all 60 built-in Excel table styles with themed bands, borders and totals.
- Read compressed and plain XML Excel region maps, chart data, waterfall totals, worksheet and cached hierarchies, histogram limits, custom ratings, color scales and data bars. Block lossy workbook saves even when chart data is missing.
- Keep closed workbooks, discarded undo steps and old copies from changing their replacements.

- Write standard Gnumeric XML without a false application version and refuse saves that need private extensions.

- Save fixed-layout XLSX pivots with current records, including after ODS saves.
- Keep Excel table growth, structured references and table styling through ODS saves.
- Grow pivots with multiple label rows or columns and preserve Calc’s custom subtotals.
- Save plain XLSX files and preserve external package parts on supported cell edits.
- Keep rotated and mirrored Excel PNG and JPEG pictures in Gnumeric and ODS.
- Warn about skipped chart extensions, unsupported pictures, extended rules and broken links.
- Filter edits by date groups, calendar periods, averages, colors and icons.
- Refresh pivot percentages, cumulative totals, simultaneous measures and calendar filters.
- Recalculate formula thresholds for conditional colors, bars and icons.
- Calculate Excel table references across sheets and keep table filters after conversion.

- Recalculate Excel color scales, data bars and icon sets after edits and reopening saved sheets.
- Refresh grouped and filtered pivot results with explicit subtotals.

- Refresh ATL_LAST formulas and dependent cells when a host supplies a tag feed.
- Update overlapping filters after edits, paste and changes to formulas on other sheets.
- Use less memory for sparse Excel rules and open overlapping ranges, groups and linked pictures.
- Refresh Excel pivot results after source edits, including after ODS saves.
- Recalculate sparse and array what-if tables, logarithmic fits, normality tests and time series after edits.
- Report known Excel import omissions and recalculate additional scientific and matrix functions.
- List unsupported functions in formulas and defined names for document editors.
- Recalculate bonds, calendar dates, complex arithmetic and probability formulas after edits.
- Preserve cached array results when saving Gnumeric files.
- Preserve backward references in rules from older, smaller Gnumeric sheets.
- Keep charts on duplicated sheets linked to the copied cells.
- Recalculate financial formulas when editing and reopening workbooks.
- Recalculate LET, FILTER and AGGREGATE, including hidden rows and nested totals.

- Recalculate normal probabilities and t-tests after edits and reopening saved files.
- Read Excel chart gaps, overlap and doughnut hole sizes written with a percent sign.
- Recalculate supported Excel regex formulas after edits, copying and reopening.
- Keep workbooks with formulas, looks, sheets, names, copying and undo.
- Open `.gnumeric`, `.xlsx`, `.ods` and CSV files. Save `.gnumeric`, `.ods` and CSV.
- Give charts as data for a program that draws them.
