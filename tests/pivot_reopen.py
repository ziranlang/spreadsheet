"""Exercise the public Workbook interface on ZX with generated pivot documents."""
import argparse
import json
import pathlib
import tempfile

import pivot_layouts
import pivots
import values


PROGRAM = '''
function verify(bytes: Uint8Array, results: string[], grouped: boolean, warning: string): void {
  let book = openWorkbook(bytes, "source.xlsx");
  check("no private Gnumeric pivot", !!book.fileBytes("report.gnumeric"), false);
  for (const format of ["xlsx", "ods"]) {
    if (format !== "xlsx") {
      const saved = book.fileBytes("report." + format)!;
      book.free();
      book = openWorkbook(saved, "report." + format);
    }
    check("omissions", book.importOmissions().join(","), warning);
    for (let i = 0; i < results.length; i++) {
      check(format + " P" + (i + 1), book.cellDisplay(0, i, 15), results[i]);
    }
    const before = book.snapshot()!;
    check("edit", book.setCell(0, grouped ? 4 : 1, grouped ? 1 : 2, "37"), true);
    check("edited", book.cellValue(0, grouped ? 5 : 4, 15), 37);
    check("undo", book.restore(before), true);
    before.release();
    check("restored", book.cellValue(0, grouped ? 5 : 4, 15), 20);
  }
  const source = grouped ? 7 : 19;
  const expected = grouped ? 60 : 100;
  const beforeSource = book.snapshot()!;
  check("edit source", book.setCell(0, 2, source, "37"), true);
  check("detail", book.cellValue(0, grouped ? 4 : 1, grouped ? 1 : 2), warning ? 20 : 37);
  check("grand total", book.cellValue(0, 0, 15), warning ? expected : expected + 17);
  check("undo source", book.restore(beforeSource), true);
  beforeSource.release();
  check("original total", book.cellValue(0, 0, 15), expected);
  check("original source", book.cellValue(0, 2, source), 20);
  if (!warning) {
    const beforeArray = book.snapshot()!;
    check("source array", book.setArray(0, 1, source, 2, source, "={12;23}"), true);
    check("array total", book.cellValue(0, 0, 15), expected + 5);
    check("undo array", book.restore(beforeArray), true);
    beforeArray.release();
    const beforeItem = book.snapshot()!;
    check("new item", book.setCell(0, 2, grouped ? 5 : 17, "West"), true);
    check("new item warnings", book.importOmissions().join(","), grouped ? "pivotTable" : "");
    if (!grouped) {
      check("new row", book.cellDisplay(0, 3, 0), "West");
      check("moved grand total", book.cellDisplay(0, 4, 0), "Grand Total");
      check("West lookup", book.cellValue(0, 10, 15), 20);
      check("expanded total", book.cellValue(0, 4, 3), 100);
    }
    check("intact total", book.cellValue(0, 0, 15), expected);
    check("undo new item", book.restore(beforeItem), true);
    if (!grouped) {
      check("growth obstacle", book.setCell(0, 4, 0, "keep"), true);
      check("blocked growth", book.setCell(0, 2, 17, "West"), true);
      check("unavailable layout", book.importOmissions().join(","), "pivotTable");
      check("intact obstacle", book.cellDisplay(0, 4, 0), "keep");
      check("unchanged layout", book.cellDisplay(0, 3, 0), "Grand Total");
      check("undo blocked growth", book.restore(beforeItem), true);
    }
    beforeItem.release();
    check("restored warnings", book.importOmissions().join(","), "");
  }
  let amount = 20;
  for (let round = 0; round < 2; round++) {
    const format = "ods";
    amount += 9;
    check("change source", book.setCell(0, 2, source, String(amount)), true);
    check("no private pivot after edit", !!book.fileBytes("edited.gnumeric"), false);
    const saved = book.fileBytes("edited." + format)!;
    book.free();
    book = openWorkbook(saved, "edited." + format);
    check("saved input", book.cellValue(0, 2, source), amount);
    check("saved total", book.cellValue(0, 0, 15), warning ? expected : expected + amount - 20);
    check("saved lookup", book.cellValue(0, grouped ? 5 : 4, 15), warning ? 20 : amount);
    check("isolation", book.cellValue(0, grouped ? 1 : 5, 15), grouped ? 3 : 1000);
    check("saved warnings", book.importOmissions().join(","), warning);
    const excel = book.fileBytes("edited.xlsx");
    if (warning || grouped) {
      check("unsafe conversion", !!excel, false);
    } else {
      check("Excel conversion", !!excel, true);
      const copy = openWorkbook(excel!, "edited.xlsx");
      check("Excel omissions", copy.importOmissions().join(","), "");
      check("Excel total", copy.cellValue(0, 0, 15), expected + amount - 20);
      check("Excel refresh", copy.setCell(0, 2, source, "21"), true);
      check("Excel detail", copy.cellValue(0, 4, 15), 21);
      check("Excel updated total", copy.cellValue(0, 0, 15), expected + 1);
      check("Excel resave", !!copy.fileBytes("edited.xlsx"), true);
      copy.free();
    }
  }
  book.free();
}
'''


def source(folder):
    text = values.PROGRAM.split('function sumOf')[0]
    reopen = (values.run.HERE / 'reopen.ts').read_text()
    text += reopen[reopen.index('function check'):reopen.index('function reopen')] + PROGRAM
    for name in ('ordered', 'reversed', 'grouped', 'missing'):
        path = folder / f'{name}.xlsx'
        grouped = name == 'grouped'
        if grouped:
            pivot_layouts.write_report(path)
        else:
            records = {'reversed': 'present', 'missing': 'missing'}.get(name)
            pivots.write_book(path, name == 'reversed', records)
        data, size = values.packed(path)
        expected = [v for _, v in (pivot_layouts.CASES if grouped else pivots.CASES)]
        warning = 'pivotTable' if name == 'missing' else ''
        text += (f'verify(decode("{data}", {size}), {json.dumps(expected)}, '
                 f'{json.dumps(grouped)}, "{warning}");\n')
    return text + 'console.log("pivot reopen passed");\nconsole.log("end");\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', choices=values.ENGINES, action='append')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        values.build('pivot_reopen', source(pathlib.Path(directory)))
    for engine in args.engine or ['zx']:
        lines = values.on(engine, 'pivot_reopen')
        assert 'pivot reopen passed' in lines, lines[-5:]
        print(engine, 'pivot reopen passed', flush=True)
