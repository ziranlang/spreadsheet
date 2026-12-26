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
  for (const format of ["xlsx", "gnumeric", "ods", "gnumeric"]) {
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
