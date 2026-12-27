"""Synthetic ECMA-376 DrawingML groups and package-local picture links."""
import pathlib
import struct
import subprocess
import tempfile
import zipfile
import zlib

import run
from omissions import OFFICE, SHEET, relations


def pixel():
    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(b'\0\xff\0\0')) + chunk(b'IEND', b''))


def document(path, drawing, plots="", media=None):
    spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><bookViews><workbookView/></bookViews><sheets>'
                     '<sheet name="S" sheetId="1" r:id="r1"/></sheets></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml')))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetViews><sheetView workbookViewId="0"/></sheetViews><sheetData><row r="12"><c r="F12"><v>1</v></c></row></sheetData><drawing r:id="r1"/></worksheet>')
        out.writestr('xl/_rels/s.xml.rels', relations(('drawing', 'drawing.xml')))
        out.writestr('xl/drawing.xml',
                     '<wsDr xmlns="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing" '
                     f'xmlns:r="{OFFICE}" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">'
                     f'{drawing}</wsDr>')
        links = relations(('image', 'media/pixel.png'), ('image', 'media/pixel.png'),
                          ('image', 'media/missing.png'), ('chart', 'media/pixel.png'),
                          ('chart', 'chart.xml'))
        out.writestr('xl/chart.xml', '<chartSpace xmlns="http://schemas.openxmlformats.org/drawingml/2006/chart">'
                     f'<chart><plotArea>{plots}</plotArea></chart></chartSpace>')
        out.writestr('xl/_rels/drawing.xml.rels', links.replace('Id="r2"', 'Id="r2" TargetMode="External"'))
        out.writestr('xl/media/pixel.png', media if media is not None else pixel())


def anchor(x, y, w, h, content):
    return (f'<absoluteAnchor><pos x="{12700*x}" y="{12700*y}"/>'
            f'<ext cx="{12700*w}" cy="{12700*h}"/>{content}</absoluteAnchor>')


def shape(x, y, w, h, flip=''):
    return (f'<sp><spPr><a:xfrm {flip}><a:off x="{x}" y="{y}"/><a:ext cx="{w}" cy="{h}"/>'
            '</a:xfrm><a:prstGeom prst="rect"/></spPr><txBody><a:p><a:r><a:t>Box</a:t></a:r>'
            '</a:p></txBody></sp>')


def check(tool, path):
    def read(body, warning=b'', plots=''):
        document(path, body, plots)
        actual = subprocess.check_output([tool, path, '--omissions'])
        assert actual == warning, actual
        data = subprocess.check_output([tool, path, path.with_suffix(".gnumeric")])
        return [line for line in data.splitlines() if line.startswith(b'object ')]

    extended = ('<graphicFrame><a:graphic><a:graphicData>'
                '<cx:chart xmlns:cx="http://schemas.microsoft.com/office/drawing/2014/chartex" r:id="r5"/>'
                '</a:graphicData></a:graphic></graphicFrame>')
    alternate = ('<mc:AlternateContent xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006">'
                 '<mc:Choice Requires="cx">{}</mc:Choice><mc:Fallback/></mc:AlternateContent>')
    for body in (anchor(0, 0, 40, 40, extended), anchor(0, 0, 40, 40, alternate.format(extended)),
                 alternate.format(anchor(0, 0, 40, 40, extended))):
        assert read(body + anchor(0, 0, 30, 30, shape(0, 0, 30, 30)), b'chart\n') == read(
            anchor(0, 0, 30, 30, shape(0, 0, 30, 30)))
    classic = anchor(0, 0, 40, 40, extended.replace('http://schemas.microsoft.com/office/drawing/2014/chartex',
                                                   'http://schemas.openxmlformats.org/drawingml/2006/chart'))
    line = '<lineChart><ser><val><numRef><f>S!$A$1:$A$3</f></numRef></val></ser></lineChart>'
    expected_line = read(classic, plots=line)
    assert len(expected_line) == 1, expected_line
    for chart in ('stockChart', 'surfaceChart', 'surface3DChart'):
        assert not read(classic, b'chart\n', f'<{chart}/>')
        assert read(classic, b'chart\n', f'<{chart}/>' + line) == expected_line
    for index in (1, 2, 6):
        assert not read(classic.replace('r5', f'r{index}'), b'chart\n')

    inner = ('<grpSp><grpSpPr><a:xfrm flipV="1"><a:off x="30" y="40"/><a:ext cx="80" cy="40"/>'
             '<a:chOff x="0" y="0"/><a:chExt cx="40" cy="20"/></a:xfrm></grpSpPr>'
             + shape(5, 5, 10, 10) + '</grpSp>')
    group = ('<grpSp><grpSpPr><a:xfrm flipH="1"><a:off x="0" y="0"/><a:ext cx="100" cy="80"/>'
             '<a:chOff x="10" y="20"/><a:chExt cx="200" cy="160"/></a:xfrm></grpSpPr>'
             + shape(30, 40, 40, 20) + inner + '</grpSp>')
    expected = read(anchor(80, 30, 20, 10, shape(0, 0, 20, 10, 'flipH="1"'))
                    + anchor(85, 35, 10, 10, shape(0, 0, 10, 10, 'flipH="1" flipV="1"')))
    assert len(expected) == 2, expected
    assert read(anchor(10, 20, 100, 80, group)) == expected
    start = '<from><col>0</col><colOff>127000</colOff><row>0</row><rowOff>254000</rowOff></from>'
    assert read(f'<oneCellAnchor>{start}<ext cx="1270000" cy="1016000"/>{group}</oneCellAnchor>') == expected
    assert not read(anchor(0, 0, 100, 80, group.replace('cx="200"', 'cx="0"')), b'groupedShapes\n')
    assert not read(anchor(0, 0, 100, 80, group.replace('flipH="1"', 'rot="5400000"')), b'groupedShapes\n')

    def picture(attrs):
        return anchor(1, 2, 20, 30, f'<pic><blipFill><a:blip {attrs}/></blipFill>'
                      '<spPr><a:prstGeom prst="rect"/></spPr></pic>')

    image = read(picture('r:embed="r1"'))
    assert len(image) == 1 and b'SheetObjectImage' in image[0], image
    def transformed(attrs):
        return picture('r:embed="r1"').replace('<spPr>', f'<spPr><a:xfrm {attrs}/>')

    for attrs in ('flipH="1"', 'flipV="true"', 'rot="5400000"', 'rot="-10800000"'):
        assert b'image-type="svg"' in read(transformed(attrs))[0]
    for attrs in ('rot="bad"', 'flipH="bad"', 'rot="2147483648"'):
        assert not read(transformed(attrs), b'pictureTransform\n')
    assert read(transformed('rot="10800000" flipH="1" flipV="1"')) == image
    assert read(picture('r:link="r1"')) == image
    assert read(picture('r:link="r2" r:embed="r1"'), b'linkedPicture\n') == image
    for index in (2, 3, 4, 5):
        assert not read(picture(f'r:link="r{index}"'), b'linkedPicture\n')


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    with tempfile.TemporaryDirectory() as folder:
        check(tool, pathlib.Path(folder) / 'drawing.xlsx')
    print('Synthetic XLSX group transforms, linked pictures and chart diagnostics passed')
