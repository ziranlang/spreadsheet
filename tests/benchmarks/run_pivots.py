"""Build the native pivot benchmark and print medians in microseconds of process CPU."""
import os
import pathlib
import statistics
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import pivot_layouts
import pivots
import run


def benchmark(folder):
    tool = folder / 'pivots'
    cc = os.environ.get('CC', 'cc')
    subprocess.run([cc, '-std=c99', '-O2', HERE / 'pivots.c', *run.SOURCES, '-lm', '-o', tool],
                   check=True)
    print('fixture format import_us save_us reopen_us edit_us refresh_us bytes')
    for name in ('ordered', 'reversed', 'grouped', '4096-rows'):
        path = folder / f'{name}.xlsx'
        grouped = name == 'grouped'
        repeats = 1024 if name == '4096-rows' else 1
        if grouped:
            pivot_layouts.write_report(path)
        else:
            pivots.write_book(path, name == 'reversed', 'present' if name == 'reversed' else None,
                              repeats=repeats)
        for i, fmt in enumerate(('gnumeric', 'ods')):
            output = subprocess.check_output([tool, path, str(i), str(int(grouped)), '32',
                                              str(repeats)], text=True)
            rows = [list(map(float, row.split())) for row in output.splitlines()]
            assert len(rows) == 32 and all(len(row) == 6 for row in rows)
            medians = [statistics.median(col) for col in zip(*rows[1:])]
            print(name, fmt, *medians[:-1], int(medians[-1]))


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as directory:
        benchmark(pathlib.Path(directory))
