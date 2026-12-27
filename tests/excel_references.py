"""Check local LibreOffice/core test workbooks without redistributing fixtures.

Pass a directory holding the ten chart2/qa/extras/data/xlsx and two
sc/qa/unit/data/xlsx files below. Read their worksheet values separately
from the chart importer. No network access or installed Excel is needed.
"""
from pathlib import Path
import base64
import re
import zlib
import subprocess
import sys
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from openpyxl import load_workbook
import run


if __name__ == '__main__':
    folder = Path(sys.argv[1])
    reader, = run.build([run.HERE / 'files.c'])

    def lines(path, option):
        return subprocess.check_output([reader, path, option], text=True).splitlines()

    for name, kind in [('waterfall', 12), ('waterfall2', 12), ('funnel1', 13),
                       ('SimpleHistogram', 14), ('paretoLine', 15), ('boxWhisker', 16),
                       ('treemap', 17), ('sunburst', 18),
                       ('tdf163727_histogram_underflow_overflow', 14)]:
        path = folder / (name + '.xlsx')
        sheet = load_workbook(path, read_only=True, data_only=True).active
        with ZipFile(path) as archive:
            names = ET.fromstring(archive.read('xl/workbook.xml')).findall('.//{*}definedName')
        expected = []
        for ref in names:
            if ref.get('name').startswith('_xlchart.'):
                cells = sheet[ref.text.split('!')[1].replace('$', '')]
                if kind in (17, 18) and len(cells[0]) > 1:
                    labels = [cell.value or '' for row in cells for cell in row]
                    assert lines(path, '--plot-labels') == labels, name
                    continue
                expected.append([kind, 0] + [cell.value for row in cells for cell in row])
        actual = [list(map(float, line.split())) for line in lines(path, '--plot-values')]
        assert actual and actual == expected, (name, actual, expected)
        if name.startswith('tdf163727'):
            assert lines(path, '--binning') == ['11 14 2 0 0']
        assert 'chart' in lines(path, '--omissions')
        sheet.parent.close()
    regions = folder / 'regionMap.xlsx'
    assert lines(regions, '--plot-values') == ['19 0 4 3 5 4 5 6 7 5 4 5']
    geo = lines(regions, '--geography')
    assert 'a\tCameroun\tCameroon' in geo and 'c\tOpenStreetMap' in geo
    paths = [row.split('\t') for row in geo if row.startswith('p\t')]
    assert len({name for _, name, _ in paths}) == 59
    with ZipFile(regions) as archive:
        chart = ET.fromstring(archive.read('xl/charts/chartEx1.xml'))
    compressed = base64.b64decode(chart.find('.//{*}binary').text)
    cache = ET.fromstring(zlib.decompressobj(-15).decompress(compressed, 8 << 20))
    bounds = {el.get('entityName'): [float(el.get(k)) for k in ('west', 'east', 'south', 'north')]
              for el in cache.findall('.//{*}geoData')}
    count = 0
    for _, name, path in paths:
        west, east, south, north = bounds[name]
        for x, y in re.findall(r'[ML](-?\d+) (-?\d+)', path):
            assert west - .001 <= int(x)/1e5 <= east + .001, name
            assert south - .001 <= -int(y)/1e5 <= north + .001, name
            count += 1
    assert count == 39775, count
    assert 'chart' in lines(regions, '--omissions')
    icons = folder / 'complex_icon_set.xlsx'
    expected = [f'{col}{row} {icon} {index}' for col, icon, indexes in
                [('B', '3Triangles', [0, 1, 1, 2]), ('D', '3Stars', [0, 1, 1, 2]),
                 ('F', '5Boxes', range(5))] for row, index in enumerate(indexes, 2)]
    assert lines(icons, '--visuals') == expected
    bars = folder / 'databar.xlsx'
    results = lines(bars, '--visuals')
    assert len(results) == 20 and 'B6 ff0000ff 0.4 0' in results and 'B13 00ff00ff 0.5 1' in results
    for path in (icons, bars):
        assert 'conditionalFormatting' in lines(path, '--omissions')
    print('Ten independent ChartEx workbooks, 13 ratings and 20 data bars passed')
