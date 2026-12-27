"""Synthetic Excel extension diagnostics, write guards and preset identity."""
from io import BytesIO
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile, ZIP_DEFLATED

from openpyxl import Workbook
from openpyxl.worksheet.table import Table, TableStyleInfo

import run
from omissions import OFFICE, relations
from xlsx_drawings import anchor

MC = 'http://schemas.openxmlformats.org/markup-compatibility/2006'
X14 = 'http://schemas.microsoft.com/office/spreadsheetml/2009/9/main'
CX = 'http://schemas.microsoft.com/office/drawing/2014/chartex'
RULES = ('<extLst><ext uri="{78C0D931-6437-407d-A8EE-F0AAD7539E65}">'
         '<x14:conditionalFormattings><x14:conditionalFormatting>'
         '<x14:cfRule type="iconSet" priority="1" id="{951DB1C1-8171-4545-AC48-09599D8FADCB}">'
         '<x14:iconSet iconSet="3Stars"><x14:cfvo type="min"/>'
         '<x14:cfvo type="percent"><xm:f>33</xm:f></x14:cfvo>'
         '<x14:cfvo type="percent"><xm:f>67</xm:f></x14:cfvo></x14:iconSet>'
         '</x14:cfRule><xm:sqref>A1:A3</xm:sqref></x14:conditionalFormatting>'
         '</x14:conditionalFormattings></ext></extLst>')


def fixture(path, content, chart=False):
    book = Workbook()
    book.active.append([7, 'old', '=A1*2'])
    book.active.append([-3, 'loss'])
    book.active.append([2, 'gain'])
    book.create_sheet('Other')['A1'] = True
    seed = BytesIO()
    book.save(seed)
    with ZipFile(seed) as src:
        parts = {name: src.read(name) for name in src.namelist()}
    sheet = 'xl/worksheets/sheet1.xml'
    spaces = (f'xmlns:mc="{MC}" xmlns:x14="{X14}" xmlns:r="{OFFICE}" '
              'xmlns:xm="http://schemas.microsoft.com/office/excel/2006/main"')
    parts[sheet] = parts[sheet].replace(b'<worksheet ', f'<worksheet {spaces} '.encode()).replace(
        b'</worksheet>', content.encode() + b'</worksheet>')
    if chart:
        parts['xl/worksheets/_rels/sheet1.xml.rels'] = relations(('drawing', '../drawings/d.xml'))
        frame = (f'<graphicFrame><a:graphic><a:graphicData uri="{CX}">'
                 '<cx:chart r:id="r1"/></a:graphicData></a:graphic></graphicFrame>')
        parts['xl/drawings/d.xml'] = (
            '<wsDr xmlns="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing" '
            f'xmlns:r="{OFFICE}" xmlns:cx="{CX}" xmlns:mc="{MC}" '
            'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">'
            '<mc:AlternateContent><mc:Choice Requires="cx">' + anchor(0, 0, 80, 40, frame) +
            '</mc:Choice><mc:Fallback/></mc:AlternateContent></wsDr>')
        parts['xl/drawings/_rels/d.xml.rels'] = relations(('chartEx', '../charts/c.xml')).replace(
            OFFICE + '/chartEx', 'http://schemas.microsoft.com/office/2014/relationships/chartEx')
        parts['xl/charts/c.xml'] = (f'<chartSpace xmlns="{CX}"><chartData/><chart><plotArea>'
            '<plotAreaRegion><series layoutId="waterfall"/></plotAreaRegion></plotArea></chart></chartSpace>')
        if chart == 'live':
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('<chartData/>',
                '<chartData><data id="4"><strDim type="cat"><f>Sheet!$B$1:$B$3</f></strDim>'
                '<numDim type="val"><f>Sheet!$A$1:$A$3</f></numDim></data></chartData>').replace(
                'layoutId="waterfall"/>', 'layoutId="waterfall"><dataId val="4"/></series>')
        parts['[Content_Types].xml'] = parts['[Content_Types].xml'].replace(b'</Types>',
            b'<Override PartName="/xl/drawings/d.xml" ContentType="application/vnd.openxmlformats-officedocument.drawing+xml"/>'
            b'<Override PartName="/xl/charts/c.xml" ContentType="application/vnd.ms-office.chartex+xml"/></Types>')
    with ZipFile(path, 'w', ZIP_DEFLATED) as out:
        for name, data in parts.items():
            out.writestr(name, data)


def wrapped_rules():
    out = BytesIO()
    fixture(out, '<mc:AlternateContent><mc:Choice Requires="x14">' + RULES +
            '</mc:Choice><mc:Fallback/></mc:AlternateContent>')
    return out.getvalue()


if __name__ == '__main__':
    reader, writer = run.build([run.HERE / 'files.c', run.HERE / 'xlsx_write.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'source.xlsx'
        saved = path.with_suffix('.ods')

        def check(expected):
            actual = subprocess.check_output([reader, path, '--omissions'], text=True).splitlines()
            assert actual == expected, (actual, expected)
            subprocess.run([writer, path, path.with_name('unused.xlsx'), 'omitted'], check=True)

        fixture(path, '<drawing r:id="r1"/>', True)
        check(['chart'])
        fixture(path, '<drawing r:id="r1"/>', 'live')
        check(['chart'])
        subprocess.run([reader, path, '--waterfall'], check=True)
        fixture(path, RULES)
        check(['conditionalFormatting'])
        subprocess.run([reader, path, '--stars'], check=True)
        path.write_bytes(wrapped_rules())
        check(['conditionalFormatting'])
        subprocess.run([reader, path, '--stars'], check=True)
        book = Workbook()
        book.active.append([7, 'old', '=A1*2'])
        book.create_sheet('Other')['A1'] = True
        names = set()
        for family, count in [('Light', 21), ('Medium', 28), ('Dark', 11)]:
            for i in range(1, count + 1):
                name = f'TableStyle{family}{i}'
                row = 3 + 4 * len(names)
                names.add(name)
                book.active[f'A{row}'] = 'Price'
                book.active[f'A{row+1}'] = 3
                book.active[f'A{row+2}'] = 5
                table = Table(displayName=f'T_{family}_{i}', ref=f'A{row}:A{row+2}')
                table.tableStyleInfo = TableStyleInfo(name=name, showRowStripes=True)
                book.active.add_table(table)
        book.save(path)
        check(['table'])
        subprocess.run([reader, path, saved, 'ods'], check=True, stdout=subprocess.DEVNULL)
        with ZipFile(saved) as archive:
            root = ET.fromstring(archive.read('content.xml'))
            styles = root.findall('.//{*}tableStyleInfo')
            assert {s.get('name') for s in styles if s.get('showRowStripes') == '1'} == names
        print('ChartEx, two x14 layouts, 60 ODS table preset names and XLSX write guards passed')
