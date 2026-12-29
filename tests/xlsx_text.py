"""Foreign rich strings and whitespace-sensitive scalar edits."""
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

import openpyxl
import run

SHEET = 'xl/worksheets/sheet1.xml'
SPACE = '{http://www.w3.org/XML/1998/namespace}space'


def check(exe, folder, original):
    base, source, saved = (folder / name for name in ('base.xlsx', 'in.xlsx', 'out.xlsx'))
    book = openpyxl.Workbook()
    book.active.append(['placeholder', original])
    book.save(base)
    # Escape inside the first run, then a literal sequence split across runs.
    rich = b'<r><t>_x0041_/_x00</t></r><r><t>42_</t></r>'
    with ZipFile(base) as src, ZipFile(source, 'w') as dst:
        for name in src.namelist():
            data = src.read(name)
            if name == SHEET:
                assert b'<t>placeholder</t>' in data
                data = data.replace(b'<t>placeholder</t>', rich)
                if original == 'extension':
                    data = data.replace(b'<t>extension',
                                        b'<t xmlns:e="urn:extra" e:space="preserve">extension')
            dst.writestr(name, data)
    edit = '  café & tea\t'
    subprocess.run([exe, source, saved, 'A/_x0042_', edit], check=True)
    with ZipFile(saved) as z:
        data = z.read(SHEET)
        assert rich in data
        leaf = ET.fromstring(data).find('.//{*}c[@r="B1"]/{*}is/{*}t')
        assert leaf.get(SPACE) == 'preserve' and leaf.text == edit
    assert openpyxl.load_workbook(saved).active['B1'].value == edit


if __name__ == '__main__':
    exe, = run.build([run.HERE / 'cell_text.c'])
    with tempfile.TemporaryDirectory() as tmp:
        for old in ('old', ' old ', 'extension'):
            check(exe, Path(tmp), old)
    print('XLSX rich runs and three inline whitespace edits passed')
