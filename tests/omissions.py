"""Exercise import diagnostics on tiny synthetic OOXML packages."""
import pathlib
import subprocess
import tempfile
import zipfile

import run

OFFICE = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
PACKAGE = 'http://schemas.openxmlformats.org/package/2006/relationships'
SHEET = 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'


def relations(*targets):
    entries = ''.join(
        f'<Relationship Id="r{i}" Type="{OFFICE}/{kind}" Target="{part}"/>'
        for i, (kind, part) in enumerate(targets, 1)
    )
    return f'<Relationships xmlns="{PACKAGE}">{entries}</Relationships>'


def check(tool, body, expected, drawings=False):
    with tempfile.TemporaryDirectory() as directory:
        path = pathlib.Path(directory) / 'book.xlsx'
        spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
        with zipfile.ZipFile(path, 'w') as out:
            out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
            out.writestr('xl/workbook.xml', f'<workbook {spaces}><sheets>'
                         '<sheet name="S" sheetId="1" r:id="r1"/></sheets></workbook>')
            out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml')))
            out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetData/>{body}</worksheet>')
            if drawings:
                out.writestr('xl/_rels/s.xml.rels', relations(('drawing', 'drawing.xml'),
                             ('table', 'table.xml'), ('pivotTable', 'pivot.xml')))
                out.writestr('xl/table.xml', f'<table {spaces} name="T" ref="A1:A2"/>')
                out.writestr('xl/pivot.xml', f'<pivotTableDefinition {spaces} name="P"/>')
                out.writestr('xl/drawing.xml',
                    '<wsDr xmlns="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing" '
                    f'xmlns:r="{OFFICE}" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">'
                    '<oneCellAnchor><grpSp/></oneCellAnchor><oneCellAnchor><pic><blipFill>'
                    '<a:blip r:link="r1"/></blipFill></pic></oneCellAnchor></wsDr>')
        actual = subprocess.check_output([tool, path, '--omissions'], text=True).splitlines()
        assert actual == expected, (actual, expected)


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    check(tool, '<autoFilter ref="A1:B2"><filterColumn colId="0"/></autoFilter>', [])
    check(tool, '<autoFilter ref="A1:B2"><filterColumn colId="0"><filters>'
                '<filter val="2"/></filters></filterColumn></autoFilter>'
                '<conditionalFormatting sqref="B2"><cfRule type="dataBar"/>'
                '<cfRule type="colorScale"/><cfRule type="iconSet"/>'
                '<cfRule type="dataBar"/></conditionalFormatting>',
          ['colorScale', 'dataBar', 'iconSet'])
    check(tool, '<drawing r:id="r1"/>',
          ['table', 'pivotTable', 'groupedShapes', 'linkedPicture'], True)
    extended = ('<extLst><ext uri="{78C0D931-6437-407d-A8EE-F0AAD7539E65}">'
                '<v:conditionalFormattings xmlns:v="http://schemas.microsoft.com/office/spreadsheetml/2009/9/main">'
                '<v:conditionalFormatting><v:cfRule type="dataBar" priority="1"/>'
                '<xm:sqref xmlns:xm="http://schemas.microsoft.com/office/excel/2006/main">A1</xm:sqref>'
                '</v:conditionalFormatting></v:conditionalFormattings></ext></extLst>')
    check(tool, extended, ['conditionalFormatting'])
    check(tool, extended.replace('2009/9/main', 'other'), [])
    print('5 synthetic import reports passed')
