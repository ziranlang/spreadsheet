"""Compare all built-in styles with Excel's Design gallery, without network I/O.

Reference https://cdn.ablebits.com/_img-blog/table-styles/excel-table-styles.png
Pass the original PNG as an optional argument to repeat the pixel sampling.
"""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

from openpyxl import Workbook
from openpyxl.worksheet.table import Table, TableStyleInfo
from openpyxl.writer.theme import theme_xml

import run

FAMILIES = [('Light', 21, 85, 1), ('Medium', 28, 324, 0), ('Dark', 11, 563, 0)]
ACCENTS = '5B9BD5 ED7D31 A5A5A5 FFC000 4472C4 70AD47'.split()
# Each digest covers eight RGB samples per preset, in gallery order.
DIGEST = 'e8bc29fd7ec5e117a36f1bcecf274c6152c9263658e6fcacfdfe2eb6b863e903'


def samples(path):
    from PIL import Image
    assert hashlib.sha256(path.read_bytes()).hexdigest() == '5350e763d8007bd5099ff5e511bafb1ddd7e1098390f8edd6f85a176e1e65c6a'
    image = Image.open(path).convert('RGB')
    for _, count, top, skip in FAMILIES:
        for i in range(skip, count + skip):
            x, y = 6 + 69 * (i % 7), top + 54 * (i // 7)
            # Top, header, separator, band, body, bottom, left and internal edge.
            points = [(3, d) for d in (0, 2, 9, 11, 20, 45)] + [(0, 11), (12, 11)]
            yield ' '.join('%02x%02x%02x' % image.getpixel((x + dx, y + dy))
                           for dx, dy in points)


def fixture(path):
    book = Workbook()
    theme = theme_xml
    for old, new in zip('4F81BD C0504D 9BBB59 8064A2 4BACC6 F79646'.split(), ACCENTS):
        assert old in theme
        theme = theme.replace(old, new)
    book.loaded_theme = theme.encode()
    names = [f'TableStyle{family}{i+1}' for family, count, _, _ in FAMILIES for i in range(count)]
    for extra, sheet in enumerate((book.active, book.create_sheet())):
        for i, name in enumerate(names):
            row = 6 * i + 1
            for col in range(1, 5):
                sheet.cell(row, col, f'Header{col}')
                for offset in range(1, 5):
                    sheet.cell(row + offset, col, offset)
            table = Table(displayName=f'T_{extra}_{i}', ref=f'A{row}:D{row+4}', totalsRowCount=extra)
            table.tableStyleInfo = TableStyleInfo(name=name, showRowStripes=not extra,
                showFirstColumn=bool(extra), showLastColumn=bool(extra), showColumnStripes=bool(extra))
            sheet.add_table(table)
    book.save(path)
    return names


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'table_gallery.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'gallery.xlsx'
        names = fixture(path)
        actual = subprocess.check_output([tool, path], text=True).splitlines()
        assert len(actual) == len(names) == 60
        if len(sys.argv) > 1:
            expected = list(samples(Path(sys.argv[1])))
            for name, got, want in zip(names, actual, expected):
                assert got == want, (name, got, want)
        assert hashlib.sha256('\n'.join(actual).encode()).hexdigest() == DIGEST
        print('60 Excel presets, 480 RGB samples and 2400 ODS cell styles passed')
