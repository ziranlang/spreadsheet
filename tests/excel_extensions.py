"""Synthetic Excel extension diagnostics, write guards and preset identity."""
from io import BytesIO
import base64
import zlib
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


def geography(inline=False):
    def ring(start):
        digits = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-'
        result = '1,'
        for x, y in [(start, 0), (100000, 0), (0, 100000), (-100000, 0), (0, -100000)]:
            a, b = [2 * abs(n) - (n < 0) for n in (x, y)]
            pair = (a+b)*(a+b+1)//2 + b
            while pair >= 32:
                result += digits[32 + pair % 32]
                pair //= 32
            result += digits[pair]
        return result

    data = ''.join(f'<geoData entityName="{name}"><geoPolygons><geoPolygon pcaRings="{ring(i * 100000)}"/>'
                   '</geoPolygons></geoData>' for i, name in enumerate(['old', 'loss', 'gain']))
    clear = f'<clear xmlns="{CX}"><geoDataEntityQueryResults>{data}</geoDataEntityQueryResults></clear>'
    if inline:
        return clear
    return base64.b64encode(zlib.compress(clear.encode(), wbits=-15)).decode()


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
        if isinstance(chart, str):
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('<chartData/>',
                '<chartData><data id="4"><strDim type="cat"><f>Sheet!$B$1:$B$3</f></strDim>'
                '<numDim type="val"><f>Sheet!$A$1:$A$3</f></numDim></data></chartData>').replace(
                'layoutId="waterfall"/>', 'layoutId="waterfall"><dataId val="4"/></series>')
        if chart == 'cached':
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace(
                '<f>Sheet!$A$1:$A$3</f>', '<f>Missing!$A$1:$A$4</f><lvl ptCount="4">'
                '<pt idx="0">9</pt><pt idx="2">-2</pt><pt idx="3">7</pt></lvl>').replace(
                '</series>', '<layoutPr><subtotals><idx val="3"/></subtotals></layoutPr></series>').replace(
                '<f>Sheet!$B$1:$B$3</f>', '<lvl ptCount="4"><pt idx="0">001</pt>'
                '<pt idx="3">Net &quot;total&quot;</pt></lvl>')
        if chart in ('regionMap', 'brokenMap', 'clearMap', 'emptyMap', 'noMap', 'badRing'):
            cache = {
                'regionMap': f'<binary>{geography()}</binary>',
                'brokenMap': '<binary>broken</binary>',
                'clearMap': geography(True),
                'emptyMap': '<clear/>',
                'badRing': geography(True).replace('pcaRings="', 'pcaRings="!', 1),
                'noMap': '',
            }[chart]
            if cache:
                cache = f'<geoCache>{cache}</geoCache>'
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('waterfall', 'regionMap').replace(
                'type="val"', 'type="colorVal"').replace('</series>',
                f'<layoutPr><geography attribution="Fixture">{cache}'
                '</geography></layoutPr></series>')
        if chart in ('histogram', 'aggregate', 'invalid-bins'):
            layout = ('<aggregation/>' if chart == 'aggregate' else
                      '<binning intervalClosed="r" underflow="0" overflow="5"><binSize val="2"/></binning>')
            if chart == 'invalid-bins':
                layout = layout.replace('overflow="5"', 'overflow="-1"')
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('waterfall', 'clusteredColumn').replace(
                '</series>', f'<layoutPr>{layout}</layoutPr></series>')
        if chart in ('cachedTree', 'liveTree', 'unevenTree'):
            levels = ('<lvl ptCount="3"><pt idx="0">East</pt><pt idx="2">West</pt></lvl>'
                      '<lvl ptCount="3"><pt idx="0">001</pt><pt idx="1">A,B</pt><pt idx="2">C</pt></lvl>')
            if chart == 'unevenTree':
                levels = levels.replace('ptCount="3"', 'ptCount="4"', 1)
            source = 'Sheet' if chart == 'liveTree' else 'Missing'
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace(
                '<f>Sheet!$B$1:$B$3</f>', f'<f>{source}!$B$1:$C$3</f>' + levels)
            chart = 'sunburst'
        if chart in ('treemap', 'sunburst'):
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('type="val"', 'type="size"').replace(
                '$B$1:$B$3', '$B$1:$C$3')
        if chart in ('funnel', 'treemap', 'sunburst', 'boxWhisker'):
            parts['xl/charts/c.xml'] = parts['xl/charts/c.xml'].replace('waterfall', chart)
        parts['[Content_Types].xml'] = parts['[Content_Types].xml'].replace(b'</Types>',
            b'<Override PartName="/xl/drawings/d.xml" ContentType="application/vnd.openxmlformats-officedocument.drawing+xml"/>'
            b'<Override PartName="/xl/charts/c.xml" ContentType="application/vnd.ms-office.chartex+xml"/></Types>')
    with ZipFile(path, 'w', ZIP_DEFLATED) as out:
        for name, data in parts.items():
            out.writestr(name, data)


def custom_rules():
    icons = ('<x14:cfIcon iconSet="3Triangles" iconId="0"/>'
             '<x14:cfIcon iconSet="NoIcons" iconId="0"/>'
             '<x14:cfIcon iconSet="5Boxes" iconId="4"/>')
    return RULES.replace('iconSet="3Stars"', 'custom="1" reverse="1" showValue="0"').replace(
        '</x14:iconSet>', icons + '</x14:iconSet>')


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
        for kind, expected in [('cached', '={"001",#N/A,#N/A,"Net ""total"""}\n12 1 9 - -2 7'), ('funnel', '13 0 7 -3 2'),
                               ('boxWhisker', '16 0 7 -3 2'), ('treemap', '17 0 7 -3 2'),
                               ('sunburst', '18 0 7 -3 2'), ('histogram', '14 0 7 -3 2'),
                               ('aggregate', '14 0 7 -3 2'), ('invalid-bins', ''),
                               ('regionMap', '19 0 7 -3 2'), ('clearMap', '19 0 7 -3 2'),
                               ('brokenMap', ''), ('emptyMap', ''), ('badRing', ''), ('noMap', '')]:
            fixture(path, '<drawing r:id="r1"/>', kind)
            check(['chart'])
            actual = subprocess.check_output([reader, path, '--plot-values'], text=True).strip()
            assert actual == expected, (kind, actual)
            subprocess.run([reader, path, '--refuse-chart-exports'], check=True)
            if kind in ('regionMap', 'clearMap'):
                geometry = subprocess.check_output([reader, path, '--geography'], text=True)
                if kind == 'regionMap':
                    binary_geometry = geometry
                else:
                    assert geometry == binary_geometry and geometry.count('p\t') == 3, geometry
        for kind in ('cachedTree', 'liveTree', 'unevenTree'):
            fixture(path, '<drawing r:id="r1"/>', kind)
            check(['chart'])
            labels = subprocess.check_output([reader, path, '--plot-labels'], text=True).splitlines()
            if kind == 'liveTree':
                assert labels[::2] == ['old', 'loss', 'gain'], labels
            elif kind == 'cachedTree':
                assert labels == ['East', '001', '', 'A,B', 'West', 'C'], labels
            else:
                assert not labels, labels
        scale = ('<x14:cfRule type="colorScale" priority="2"><x14:colorScale>'
                 '<x14:cfvo type="min"/><x14:cfvo type="max"/>'
                 '<x14:color rgb="FFFF0000"/><x14:color rgb="FF0000FF"/>'
                 '</x14:colorScale></x14:cfRule>')
        for icon, indexes in [('3Triangles', [0, 2, 1]), ('5Boxes', [0, 4, 2])]:
            rules = RULES.replace('"3Stars"', f'"{icon}" reverse="1" showValue="0"').replace(
                '<xm:sqref>', scale + '<xm:sqref>')
            if icon == '5Boxes':
                rules = rules[:rules.index('<x14:cfvo')] + ''.join(
                    f'<x14:cfvo type="percent"><xm:f>{i}</xm:f></x14:cfvo>'
                    for i in range(0, 100, 20)) + rules[rules.index('</x14:iconSet>'):]
            fixture(path, rules)
            check(['conditionalFormatting'])
            actual = subprocess.check_output([reader, path, '--ratings'], text=True).splitlines()
            assert actual == [f'{icon} {n} 1 {color}' for n, color in zip(indexes,
                              ['0000ffff', 'ff0000ff', '800080ff'])], actual
        fixture(path, custom_rules())
        check(['conditionalFormatting'])
        ratings = ['5Boxes 4 1 00000000', '3Triangles 0 1 00000000', '- 0 1 00000000']
        subprocess.run([reader, path, saved, 'ods'], check=True, stdout=subprocess.DEVNULL)
        for source in (path, saved):
            actual = subprocess.check_output([reader, source, '--ratings'], text=True).splitlines()
            assert actual == ratings, (source, actual)
        for invalid in [custom_rules().replace('iconId="4"', 'iconId="5"'),
                        custom_rules().replace('<x14:cfIcon iconSet="NoIcons" iconId="0"/>', '')]:
            fixture(path, invalid)
            check(['conditionalFormatting'])
            assert not subprocess.check_output([reader, path, '--visuals'])
        bar = ('<conditionalFormatting sqref="A1:A3"><cfRule type="dataBar" priority="1">'
               '<dataBar><cfvo type="min"/><cfvo type="max"/><color rgb="FF0000FF"/></dataBar>'
               '<extLst><ext><x14:id>bar</x14:id></ext></extLst></cfRule></conditionalFormatting>'
               '<extLst><ext><x14:conditionalFormattings><x14:conditionalFormatting>'
               '<x14:cfRule type="dataBar" id="bar"><x14:dataBar minLength="0" maxLength="100">'
               '<x14:cfvo type="autoMin"/><x14:cfvo type="autoMax"/>'
               '<x14:negativeFillColor rgb="FFFF0000"/></x14:dataBar></x14:cfRule>'
               '<xm:sqref>A1:A3</xm:sqref></x14:conditionalFormatting></x14:conditionalFormattings>'
               '</ext></extLst>')
        fixture(path, bar)
        check(['conditionalFormatting'])
        bars = subprocess.check_output([reader, path, '--visuals'], text=True).splitlines()
        assert bars == ['A1 0000ffff 0.3 1', 'A2 ff0000ff 0.3 0', 'A3 0000ffff 0.3 0.5'], bars
        subprocess.run([reader, path, saved, 'ods'], check=True, stdout=subprocess.DEVNULL)
        assert subprocess.check_output([reader, saved, '--visuals'], text=True).splitlines() == bars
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
        print('Live and cached ChartEx, x14 icons, scales and bars, 60 ODS table preset names and XLSX write guards passed')
