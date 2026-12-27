"""Synthetic ECMA-376 pivot reports, physical saves and independent reads."""
from pathlib import Path
from subprocess import run as execute
from tempfile import TemporaryDirectory
from zipfile import ZipFile

import openpyxl
from omissions import relations
import pivots
import run


def package(path, seed, problem=None):
    types = {'workbook': 'sheet.main', 's': 'worksheet', 'inputs': 'worksheet',
             'p1': 'pivotTable', 'p2': 'pivotTable', 'cache1': 'pivotCacheDefinition',
             'cache2': 'pivotCacheDefinition', 'records': 'pivotCacheRecords'}
    content = '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
    content += '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
    with ZipFile(seed) as src, ZipFile(path, 'w') as dst:
        for name in src.namelist():
            xml = src.read(name)
            if problem == 'shared':
                if name == 'xl/cache2.xml':
                    continue
                if name == 'xl/_rels/workbook.xml.rels':
                    xml = relations(('worksheet', 's.xml'),
                                    ('pivotCacheDefinition', 'cache1.xml')).encode()
                if name == 'xl/workbook.xml':
                    xml = xml.replace(b'<pivotCache cacheId="2" r:id="r3"/>', b'')
                if name == 'xl/p2.xml':
                    xml = xml.replace(b'cacheId="2"', b'cacheId="1"')
                if name == 'xl/_rels/p2.xml.rels':
                    xml = xml.replace(b'cache2.xml', b'cache1.xml')
            if name.endswith('.xml'):
                mime = types[Path(name).stem]
                content += (f'<Override PartName="/{name}" ContentType="application/vnd.'
                            f'openxmlformats-officedocument.spreadsheetml.{mime}+xml"/>')
            if name == 'xl/cache1.xml':
                xml = xml.replace(b'<cacheField name="Sales"/>',
                                  b'<cacheField name="Sales"><sharedItems containsNumber="1" '
                                  b'containsInteger="1" minValue="10" maxValue="40"/></cacheField>')
            if name == 'xl/records.xml':
                if problem == 'wrong':
                    xml = xml.replace(b'<n v="10"/>', b'<n v="13"/>')
                if problem == 'short':
                    xml = xml.replace(b'<n v="10"/>', b'')
                if problem == 'index':
                    xml = xml.replace(b'<x v="1"/>', b'<x v="9"/>')
            if problem == 'link' and name == 'xl/p1.xml':
                xml = xml.replace(b'cacheId="1"', b'cacheId="2"')
            dst.writestr(name, xml)
        dst.writestr('[Content_Types].xml', content + '</Types>')


exe, = run.build([run.HERE / 'xlsx_pivot.c'])
with TemporaryDirectory() as folder:
    seed, source, saved, again = [Path(folder) / (s + '.xlsx')
                                  for s in ('seed', 'source', 'saved', 'again')]
    for sheet in ('S', 'Inputs'):
        pivots.write_book(seed, True, 'present', source_sheet=sheet)
        package(source, seed)
        for original, output, value in [(source, saved, 25), (saved, again, 55)]:
            execute([exe, original, output, 'save', str(value)], check=True)
            execute([exe, output, output, 'read', str(90 + value)], check=True)
            with ZipFile(original) as src, ZipFile(output) as dst:
                assert not dst.testzip() and src.namelist() == dst.namelist()
                for name in src.namelist():
                    if name not in ('xl/s.xml', 'xl/inputs.xml', 'xl/records.xml', 'xl/cache1.xml'):
                        assert src.read(name) == dst.read(name), name
            book = openpyxl.load_workbook(output)
            assert book[sheet]['T2'].value == value and book['S']['D4'].value == 90 + value
            table = next(t for t in book['S']._pivots if t.name == 'P1')
            stats = table.cache.cacheFields[2].sharedItems
            assert (stats.minValue, stats.maxValue) == (20, max(value, 40))
            records = table.cache.records.r
            assert len(records) == table.cache.recordCount == 4
            assert [item.v for item in records[0]._fields] == [1, 1, value]
        for mode in ('result', 'label', 'grow'):
            execute([exe, source, saved, mode, '25'], check=True)
        for problem in ('wrong', 'short', 'index', 'link'):
            package(source, seed, problem)
            execute([exe, source, saved, 'refuse', '25'], check=True)
    pivots.write_book(seed, True, 'present')
    package(source, seed, 'shared')
    execute([exe, source, saved, 'swap', '25'], check=True)
    execute([exe, saved, saved, 'read', '115'], check=True)
    report = openpyxl.load_workbook(saved)['S']
    assert report['B2'].value == report['G2'].value == 30
    assert report['B3'].value == report['G3'].value == 25
    assert len(report._pivots) == 2
    for table in report._pivots:
        assert [r._fields[0].v for r in table.cache.records.r] == [0, 1, 1, 0]
    print('XLSX pivot records, totals, independent reads and safe refusals passed')
