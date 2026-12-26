"""Check GETPIVOTDATA against saved pivot results in tiny XLSX packages."""
import gzip
import pathlib
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

import run
from pivot_layouts import cell, check_report
from omissions import OFFICE, SHEET, relations


# Column P contains formulas without cached results.
CASES = [
    ('"Sum of Sales",A1', '100'),
    ('A1:D4,"Sum of Sales"', '100'),
    ('"Sales",B2,"Region","South"', '70'),
    ('"Sales",A1,"Product","Coffee"', '60'),
    ('"Sales",A1,"Region","North","Product","Coffee"', '20'),
    ('"Sum of Sales",F1', '1000'),
    ('F1:I4,"Sum of Sales"', '1000'),
    ('"Sales",F1,"Product","Tea","Region","South"', '300'),
    ('"Missing",A1', '#REF!'),
    ('"Sales",A1,"Missing","North"', '#REF!'),
    ('"Sales",A1,"Region","West"', '#REF!'),
    ('"Sum of Sales",K1:N4', '#REF!'),
    ('K1:N4,"Sum of Sales"', '#REF!'),
    ('"Sales",A1:I4', '1000'),
]


def sheet_data():
    grid = [('Sum of Sales', 'Tea', 'Coffee', 'Grand Total'),
            ('North', 10, 20, 30), ('South', 30, 40, 70), ('Grand Total', 40, 60, 100)]
    source = [('Region', 'Product', 'Sales'), ('North', 'Tea', 10), ('North', 'Coffee', 20),
              ('South', 'Tea', 30), ('South', 'Coffee', 40)]
    rows = []
    for i, (args, _) in enumerate(CASES, 1):
        cells = []
        for columns, values, scale in [('ABCD', grid, 1), ('FGHI', grid, 10),
                                       ('KLMN', grid, 1), ('RST', source, 1), ('VWX', source, 10)]:
            if i <= len(values):
                for column, value in zip(columns, values[i - 1]):
                    cells.append((column, cell(f'{column}{i}', value * scale if isinstance(value, int) else value)))
        cells.append(('P', f'<c r="P{i}"><f>GETPIVOTDATA({args})</f></c>'))
        rows.append(f'<row r="{i}">' + ''.join(xml for _, xml in sorted(cells)) + '</row>')
    return ''.join(rows)


def write_book(path, reverse, records=None):
    # Changing shared-item order must not change the displayed axis order.
    first, second = (1, 0) if reverse else (0, 1)
    fields = ''
    axes = ''
    pivots = ''
    for axis, name, labels in [('Row', 'Region', ('North', 'South')),
                               ('Col', 'Product', ('Tea', 'Coffee'))]:
        fields += (f'<cacheField name="{name}"><sharedItems count="2">'
                   f'<s v="{labels[first]}"/><s v="{labels[second]}"/></sharedItems></cacheField>')
        pivots += (f'<pivotField axis="axis{axis}" showAll="0"><items count="3">'
                   f'<item x="{first}"/><item x="{second}"/><item t="default"/></items></pivotField>')
        tag = axis.lower()
        axes += (f'<{tag}Fields count="1"><field x="{int(axis == "Col")}"/></{tag}Fields>'
                 f'<{tag}Items count="3"><i><x v="0"/></i><i><x v="1"/></i>'
                 f'<i t="grand"><x/></i></{tag}Items>')
    spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><bookViews><workbookView/></bookViews><sheets>'
                     '<sheet name="S" sheetId="1" r:id="r1"/></sheets><pivotCaches>'
                     '<pivotCache cacheId="1" r:id="r2"/><pivotCache cacheId="2" r:id="r3"/>'
                     '</pivotCaches></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml'),
                     ('pivotCacheDefinition', 'cache1.xml'), ('pivotCacheDefinition', 'cache2.xml')))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetViews><sheetView workbookViewId="0"/>'
                     f'</sheetViews><sheetData>{sheet_data()}</sheetData></worksheet>')
        out.writestr('xl/_rels/s.xml.rels', relations(('pivotTable', 'p1.xml'), ('pivotTable', 'p2.xml')))
        for i, (location, source) in enumerate([('A1:D4', 'R1:T5'), ('F1:I4', 'V1:X5')], 1):
            out.writestr(f'xl/_rels/p{i}.xml.rels', relations(('pivotCacheDefinition', f'cache{i}.xml')))
            attrs = 'saveData="0"'
            if records and i == 1:
                attrs = 'r:id="r1" recordCount="4"'
                links = relations(('pivotCacheRecords', 'records.xml'))
                if records == 'external':
                    links = links.replace('Target=', 'TargetMode="External" Target=')
                out.writestr('xl/_rels/cache1.xml.rels', links)
                if records in ('present', 'short'):
                    if records == 'short':
                        attrs = 'r:id="r1" recordCount="5"'
                    rows = ''.join(f'<r><x v="{a}"/><x v="{b}"/><n v="{n}"/></r>'
                                   for a, b, n in [(first, first, 10), (first, second, 20),
                                                   (second, first, 30), (second, second, 40)])
                    out.writestr('xl/records.xml', f'<pivotCacheRecords {spaces} count="4">'
                                 f'{rows}</pivotCacheRecords>')
            out.writestr(f'xl/cache{i}.xml',
                         f'<pivotCacheDefinition {spaces} {attrs}><cacheSource type="worksheet">'
                         f'<worksheetSource ref="{source}" sheet="S"/></cacheSource>'
                         f'<cacheFields count="3">{fields}<cacheField name="Sales"/></cacheFields>'
                         '</pivotCacheDefinition>')
            out.writestr(f'xl/p{i}.xml',
                         f'<pivotTableDefinition {spaces} name="P{i}" cacheId="{i}" dataCaption="Values">'
                         f'<location ref="{location}" firstHeaderRow="1" firstDataRow="1" firstDataCol="1"/>'
                         f'<pivotFields count="3">{pivots}<pivotField dataField="1"/></pivotFields>{axes}'
                         '<dataFields count="1"><dataField name="Sum of Sales" fld="2" subtotal="sum"/>'
                         '</dataFields></pivotTableDefinition>')


NS = '{https://ziran-lang.org/spreadsheet/pivots/1}'


def verify_parts(tool, path, fmt):
    saved = path.with_suffix('.' + fmt)
    subprocess.run([tool, path, saved, fmt], check=True, stdout=subprocess.DEVNULL)
    if fmt == 'gnumeric':
        xml = gzip.decompress(saved.read_bytes())
    else:
        with zipfile.ZipFile(saved) as package:
            xml = package.read('content.xml')
    tables = ET.fromstring(xml).findall(f'.//{NS}pivot')
    assert [t.get('ref') for t in tables] == ['F1:I4', 'A1:D4']
    with zipfile.ZipFile(path) as source:
        for i, table in enumerate(reversed(tables), 1):
            assert table.findtext(NS + 'definition').encode() == source.read(f'xl/p{i}.xml')
            assert table.findtext(NS + 'cache').encode() == source.read(f'xl/cache{i}.xml')
            if i == 1 and 'xl/records.xml' in source.namelist():
                assert table.findtext(NS + 'records').encode() == source.read('xl/records.xml')
            else:
                assert table.find(NS + 'records') is None
    return saved


def check_damaged(tool, steps, saved):
    # Corrupt only the first definition in save order. The second must remain
    # usable without guessing a new layout from the damaged table's cells.
    xml = gzip.decompress(saved.read_bytes())
    for before, after in [(b'ref="F1:I4"', b'ref="F1:I3"'),
                          (b'&lt;field x="0"', b'&lt;field x="999"'),
                          (b'&lt;pivotTableDefinition ', b'&lt;other ')]:
        changed = xml.replace(before, after, 1)
        assert changed != xml
        damaged = saved.with_name('damaged.gnumeric')
        damaged.write_bytes(gzip.compress(changed))
        assert subprocess.check_output([tool, damaged, '--omissions']) == b'pivotTable\n'
        script = damaged.with_suffix('.txt')
        script.write_text(f'open {damaged.name}\nP6\t#REF!\nP1\t100\nsave ods\n'
                          'P6\t#REF!\nset D4\t130\nP1\t130\n')
        subprocess.run([steps, script], check=True)


def check(tool, steps):
    with tempfile.TemporaryDirectory() as directory:
        for reverse in (False, True):
            path = pathlib.Path(directory) / ('reversed.xlsx' if reverse else 'ordered.xlsx')
            write_book(path, reverse, "present" if reverse else None)
            script = path.with_suffix('.txt')
            script.write_text(f"open {path.name}\n" + """P1	100
P6	1000
set D4	101
P1	101
P6	1000
undo
P1	100
rows 1 2
P3	100
P8	1000
undo
P1	100
columns 2 -1
O1	#REF!
O6	1000
undo
P1	100
P6	1000
""")
            subprocess.run([steps, script], check=True)
            warnings = subprocess.check_output([tool, path, '--omissions'], text=True).splitlines()
            assert warnings == [], (path.name, warnings)
            checks = ''.join(f'P{n}\t{value}\n' for n, (_, value) in enumerate(CASES, 1))
            for fmt, other in [('ods', 'gnumeric'), ('gnumeric', 'ods')]:
                saved = verify_parts(tool, path, fmt)
                assert subprocess.check_output([tool, saved, '--omissions']) == b''
                script.write_text(f'open {saved.name}\n' + checks + f"""set D4	120
P1	120
P6	1000
undo
set C2	47
P5	47
save {fmt}
P5	47
duplicate S	Copy
set Copy!I4	999
save {other}
Copy!P6	999
Copy!P14	999
P6	1000
rows 1 2
save {fmt}
P3	100
P7	47
set D6	123
P3	123
undo
P3	100
columns 2 -1
save {other}
O3	#REF!
O8	1000
Copy!P1	100
""")
                subprocess.run([steps, script], check=True)
            output = subprocess.check_output([tool, path], text=True)
            results = {}
            for line in output.splitlines():
                if line.startswith('cell '):
                    _, row, column, text = line.split(' ', 3)
                    if column == '15':
                        results[int(row)] = text.partition(' -> ')[2]
            for row, (args, expected) in enumerate(CASES):
                assert results.get(row) == expected, (path.name, args, results.get(row), expected)

        check_damaged(tool, steps, path.with_suffix('.gnumeric'))
        check_report(pathlib.Path(directory), steps)
        for problem in ('missing', 'short', 'external'):
            path = pathlib.Path(directory) / f'{problem}.xlsx'
            write_book(path, False, problem)
            for doc in [path, verify_parts(tool, path, 'gnumeric'), verify_parts(tool, path, 'ods')]:
                assert subprocess.check_output([tool, doc, '--omissions'], text=True) == 'pivotTable\n'


if __name__ == '__main__':
    tool, steps = run.build([run.HERE / 'files.c', run.HERE / 'steps.c'])
    check(tool, steps)
    print('Pivot round trips and incomplete-cache diagnostics passed')
