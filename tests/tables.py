"""ECMA-376 structured references to a table on a later worksheet."""
import pathlib
import subprocess
import tempfile
import zipfile
from xml.sax.saxutils import escape

from omissions import OFFICE, SHEET, relations
import run


def worksheet(rows):
    text = f'<worksheet xmlns="{SHEET}" xmlns:r="{OFFICE}"><sheetData>'
    for i, cells in enumerate(rows, 1):
        text += f'<row r="{i}">'
        for col, value in zip('ABCDEFGHIJKLM', cells):
            tag = 'f' if isinstance(value, str) else 'v'
            text += f'<c r="{col}{i}"><{tag}>{escape(str(value))}</{tag}></c>'
        text += '</row>'
    return text + '</sheetData></worksheet>'


def write(path, grow=False, style="TableStyleMedium2"):
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook xmlns="{SHEET}" xmlns:r="{OFFICE}"><sheets>'
                     '<sheet name="Main" sheetId="1" r:id="r1"/>'
                     '<sheet name="Raw data" sheetId="2" r:id="r2"/></sheets>'
                     '<definedNames><definedName name="Prices">Sales[Price]</definedName>'
                     '</definedNames></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 'main.xml'),
                                                              ('worksheet', 'data.xml')))
        main = worksheet([[
            'SUM(Sales[Price])', 'SUM(sales[[#Data],[Units]:[Price]])',
            'SUM(Sales[[#Totals],[Price]])', 'SUM(Prices)', 'SUM(Sales)',
            'SUM(Sales[[#Headers],[Units]])', 'SUM(Sales[[#All],[Price]])',
            '"Sales[Price]"', 'SUM(Sales[Gross amount])', 'SUM(Sales[Tax \'#])', 2], [1]]).replace('</worksheet>',
                     '<autoFilter ref="A1:B2"><filterColumn colId="0"><filters><filter val="1"/>'
                     '</filters></filterColumn><filterColumn colId="1"><dynamicFilter type="unknown"/>'
                     '</filterColumn></autoFilter></worksheet>')
        if grow:
            main = main.replace('SUM(Sales[[#Totals],[Price]])', "SUM('Raw data'!$B$2:$B$4)")
        out.writestr('xl/main.xml', main)
        out.writestr('xl/data.xml', worksheet([[100, 200, 0, 0], ['Main!K1', 5, '[@Units]*[@Price]', 1],
                                               [3, 7, 'Sales[[#This Row],[Units]]*[@[Price]]', 2],
                                               [5, 12, 31, 3]]).replace('</worksheet>',
                     '<autoFilter ref="B1:B3"><filterColumn colId="0"><customFilters>'
                     '<customFilter operator="lessThan" val="20"/></customFilters>'
                     '</filterColumn></autoFilter></worksheet>'))
        out.writestr('xl/_rels/data.xml.rels', relations(('table', 'sales.xml')))
        out.writestr('xl/sales.xml', f'<table xmlns="{SHEET}" name="Sales" displayName="Sales" '
                     f'ref="A1:D4" totalsRowCount="{int(not grow)}"><autoFilter ref="A1:D{4 if grow else 3}">'
                     '<filterColumn colId="0"><filters><filter val="2"/><filter val="3"/>'
                     '</filters></filterColumn></autoFilter><tableColumns count="4">'
                     '<tableColumn name="Units"/><tableColumn name="Price"/>'
                     '<tableColumn name="Gross amount"/><tableColumn name="Tax #"/>'
                     f'</tableColumns><tableStyleInfo name="{style}" showFirstColumn="1" '
                     'showRowStripes="1"/></table>')


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'tables.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / 'structured.xlsx'
        write(path, style="TableStyleLight11")
        subprocess.run([tool, path, "light11"], check=True)
        write(path, style="TableStyleMedium9")
        subprocess.run([tool, path, "medium9"], check=True)
        write(path)
        subprocess.run([tool, path], check=True)
        write(path, True)
        saved = path.with_suffix('.ods')
        subprocess.run([tool, path, saved], check=True)
        stale = saved.with_name('stale.ods')
        with zipfile.ZipFile(saved) as src, zipfile.ZipFile(stale, 'w', compression=zipfile.ZIP_DEFLATED) as dst:
            for name in src.namelist():
                data = src.read(name)
                if name == 'content.xml':
                    start = data.index(b'<zt:binding')
                    pos = data.index(b'Sales[Price]', start)
                    data = data[:pos] + data[pos:].replace(b'Sales[Price]', b'Sales[Units]', 1)
                    assert b'TableStyleMedium2' in data
                    data = data.replace(b'TableStyleMedium2', b'PrivateStyleNameX', 1)
                dst.writestr(name, data)
        subprocess.run([tool, stale, 'metadata'], check=True)
