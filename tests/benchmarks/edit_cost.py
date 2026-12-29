"""Matched row and column edits to mixed absolute and relative formulas."""
import csv
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from construction import build, compare, run
from merge_order import verify as verify_merges


def verify(path, count):
    with ZipFile(path) as archive:
        root = ET.fromstring(archive.read('xl/worksheets/sheet1.xml'))
    formulas = [c for c in root.findall('.//{*}c') if c.find('{*}f') is not None]
    assert len(formulas) == count
    for i, cell in enumerate(formulas):
        row = i + 5
        assert cell.get('r') == f'F{row}'
        assert cell.findtext('{*}f') == f'$B$4+C{row}+SUM($D{row}:E{row})'
        assert cell.find('{*}v') is None
    # Fresh XLSX exports intentionally omit cached formula results.
    output = path.with_suffix('.csv')
    subprocess.run(['ssconvert', '--recalc', str(path), str(output)], check=True)
    with output.open() as stream:
        rows = list(csv.reader(stream))
    # ssconvert emits the used rectangle starting at B4.
    assert len(rows) == count + 1 and rows[0] == ['10', '', '', '', '']
    for i, row in enumerate(rows[1:]):
        assert row == ['', str(i), '1', '2', str(i + 13)], (i, row)


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    tools = build(folder, 'reference_edits.c', '7a1c4c1', [run.ROOT / 'document.c'])
    for tool in tools:
        subprocess.run([tool], check=True)
    for count in (500, 5000):
        print('typed formulas total_us insert_us delete_us')
        compare(tools, count, folder / 'edited.xlsx', verify, rotate=True)

        print('copied formulas total_us insert_us delete_us')
        compare(tools, count, folder / 'copied.xlsx', verify, 'copied', rotate=True)
        assert (folder / 'copied.xlsx').read_bytes() == (folder / 'edited.xlsx').read_bytes()

    tools = build(folder, 'merge_order.c', '7a1c4c1', [run.ROOT / 'document.c'])
    print('ordered sections total_us merge_us lookup_us')
    for count in (10000, 25000):
        compare(tools, count, folder / 'ordered.xlsx', verify_merges, 'ordered', rotate=True)
