"""Measure complete XLSX open and edited save, checking every package part."""
import hashlib
import io
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

import openpyxl

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import run


def fixture(path, count):
    book = openpyxl.Workbook()
    sheet = book.active
    sheet.append(['Item', 'Quantity', 'Price', 'Total', 'Paid', 'Notes'])
    for i in range(1, count + 1):
        sheet.append([f'Item {i} & café', i, i + .25, f'=B{i+1}*C{i+1}', bool(i % 2),
                      ' delivery pending ' if i % 3 else 'Stock\nchecked'])
        sheet[f'C{i+1}'].number_format = '#,##0.00'
    book.create_sheet('Notes').append(['Quarterly totals', 2026, True])
    buf = io.BytesIO()
    book.save(buf)
    with ZipFile(buf) as src, ZipFile(path, 'w') as dst:
        for name in src.namelist():
            data = src.read(name)
            if name == 'docProps/core.xml':
                data = re.sub(rb'>[0-9-]+T[0-9:.]+Z<', b'>2026-01-01T00:00:00Z<', data)
            dst.writestr(ZipInfo(name), data, compress_type=ZIP_DEFLATED)


with tempfile.TemporaryDirectory() as tmp:
    exe, source, saved = (Path(tmp) / name for name in ('mixed', 'input.xlsx', 'output.xlsx'))
    # Compile the same consumers once. Stream the baseline XML unit from Git.
    common = Path(tmp) / 'common.o'
    flags = ['cc', '-std=c99', '-O2']
    wraps = ['-Wl,--wrap=' + name for name in ('workbook_read_xlsx', 'ziran_zip_read', 'ziran_zip_add')]
    subprocess.run([*flags, *wraps, '-r', '-nostdlib', HERE / 'mixed.c',
                    *(p for p in run.SOURCES if p.name != 'xml.c'), '-o', common], check=True)
    baseline = Path(tmp) / 'baseline'
    previous = subprocess.check_output(['git', 'show', '024ceaf:xml.c'], cwd=run.ROOT)
    subprocess.run([*flags, common, '-I', run.ROOT, '-x', 'c', '-', '-lm', '-o', baseline],
                   input=previous, check=True)
    subprocess.run([*flags, common, run.ROOT / 'xml.c', '-lm', '-o', exe], check=True)
    for count in (400, 4000):
        fixture(source, count)
        print(count, 'rows')
        times = {baseline: [], exe: []}
        reference = None
        for tool in (baseline, exe, exe, baseline) * 2:
            rows = subprocess.check_output([tool, source, saved, str(count)], text=True).splitlines()
            assert len(rows) == 11
            times[tool].extend(tuple(map(float, row.split())) for row in rows)
            if reference is None:
                reference = saved.read_bytes()
            assert saved.read_bytes() == reference
        with ZipFile(source) as src, ZipFile(saved) as dst:
            assert src.namelist() == dst.namelist()
            for name in src.namelist():
                data = src.read(name)
                if name == 'xl/worksheets/sheet1.xml':
                    old = b'<t>Item 200 &amp; caf&#233;</t>'
                    assert data.count(old) == 1
                    data = data.replace(old, b'<t xml:space="preserve"> updated </t>')
                assert dst.read(name) == data, name
        reopened = openpyxl.load_workbook(saved)
        assert reopened.sheetnames == ['Sheet', 'Notes']
        assert list(reopened['Notes'].values) == [('Quarterly totals', 2026, True)]
        sheet = reopened.active
        assert sheet.max_row == count + 1 and sheet.max_column == 6
        for i, cells in enumerate(sheet.iter_rows(min_row=2), 1):
            assert [cell.value for cell in cells] == [
                ' updated ' if i == 200 else f'Item {i} & café', i, i + .25,
                f'=B{i+1}*C{i+1}', bool(i % 2),
                ' delivery pending ' if i % 3 else 'Stock\nchecked',
            ]
            assert cells[2].number_format == '#,##0.00'
            assert cells[3].data_type == 'f' and cells[4].data_type == 'b'
        reopened.close()
        for path in (source, saved):
            print(path.name, path.stat().st_size, hashlib.sha256(path.read_bytes()).hexdigest())
        for tool, samples in times.items():
            print(tool.name, 'open read parse other save read patch compress (us)', *map(statistics.median, zip(*samples)))
