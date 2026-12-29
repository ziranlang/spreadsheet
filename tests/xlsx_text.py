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
    book.active.append(['placeholder', original, '  neighbor  '])
    book.active['B1'].font = openpyxl.styles.Font(italic=True, color='AA0000')
    book.active['C1'].font = openpyxl.styles.Font(bold=True)
    book.save(base)
    # Escape inside the first run, then a literal sequence split across runs.
    rich = b'<r><t>_x0041_/_x00</t></r><r><t>42_</t></r>'
    with ZipFile(base) as src, ZipFile(source, 'w') as dst:
        for name in src.namelist():
            data = src.read(name)
            if name == SHEET:
                # Extension attributes must not override the cell address, type or style.
                assert b'<c r="A1"' in data
                data = data.replace(b'<c r="A1"',
                                    b'<c xmlns:e="urn:extra" e:r="Z1" e:t="s" e:s="7" r="A1"')
                assert b'<t>placeholder</t>' in data
                data = data.replace(b'<t>placeholder</t>', rich)
                if original == 'default':
                    data = data.replace(b'<t>default</t>',
                                        b"<t xmlns:e='urn:extra' e:space='default' "
                                        b"xml:space = 'def&#97;ult' e:note='default'>default</t>")
                if original == 'plain':
                    data = data.replace(b'<t>plain</t>', b'<t xml:space="default">plain</t>')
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
    sheet = openpyxl.load_workbook(saved).active
    assert sheet['B1'].value == edit and sheet['B1'].font.italic
    assert sheet['C1'].value == '  neighbor  ' and sheet['C1'].font.bold
    if original == 'default':
        with ZipFile(source) as src, ZipFile(saved) as dst:
            assert src.namelist() == dst.namelist()
            for name in src.namelist():
                expected = src.read(name)
                if name == SHEET:
                    expected = expected.replace(b"'def&#97;ult'", b"'preserve'").replace(
                        b'>default</t>', b'>  caf\xc3\xa9 &amp; tea\t</t>')
                assert dst.read(name) == expected, name


if __name__ == '__main__':
    exe, = run.build([run.HERE / 'cell_text.c'])
    with tempfile.TemporaryDirectory() as tmp:
        for old in ('old', ' old ', 'extension', 'default', 'plain'):
            check(exe, Path(tmp), old)
    print('XLSX rich runs and five inline whitespace edits passed')
