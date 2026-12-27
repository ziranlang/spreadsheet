"""Check GETPIVOTDATA against saved pivot results in tiny XLSX packages."""
import pathlib
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

import run
from pivot_layouts import cell, check_modes, check_report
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


def sheet_data(repeats=1):
    grid = [('Sum of Sales', 'Tea', 'Coffee', 'Grand Total'),
            ('North', 10, 20, 30), ('South', 30, 40, 70), ('Grand Total', 40, 60, 100)]
    source = [('Region', 'Product', 'Sales'), ('North', 'Tea', 10), ('North', 'Coffee', 20),
              ('South', 'Tea', 30), ('South', 'Coffee', 40)]
    expanded = source[:1] + source[1:] * repeats
    rows = []
    for i in range(1, max(len(CASES), len(expanded)) + 1):
        cells = []
        for columns, values, scale in [('ABCD', grid, repeats), ('FGHI', grid, 10),
                                       ('KLMN', grid, 1), ('RST', expanded, 1), ('VWX', source, 10)]:
            if i <= len(values):
                for column, value in zip(columns, values[i - 1]):
                    cells.append((column, cell(f'{column}{i}', value * scale if isinstance(value, int) else value)))
        if i <= len(CASES):
            args, _ = CASES[i - 1]
            cells.append(('P', f'<c r="P{i}"><f>GETPIVOTDATA({args})</f></c>'))
        rows.append(f'<row r="{i}">' + ''.join(xml for _, xml in sorted(cells)) + '</row>')
    return ''.join(rows)


def write_book(path, reverse, records=None, source_sheet="S", subtotal="sum", repeats=1):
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
    extra = '<sheet name="Inputs" sheetId="2" r:id="r4"/>' if source_sheet == 'Inputs' else ''
    links = [('worksheet', 's.xml'), ('pivotCacheDefinition', 'cache1.xml'),
             ('pivotCacheDefinition', 'cache2.xml')]
    with zipfile.ZipFile(path, 'w') as out:
        if extra:
            links.append(('worksheet', 'inputs.xml'))
            out.writestr('xl/inputs.xml', f'<worksheet {spaces}><sheetData>{sheet_data()}</sheetData></worksheet>')
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><bookViews><workbookView/></bookViews><sheets>'
                     f'<sheet name="S" sheetId="1" r:id="r1"/>{extra}</sheets><pivotCaches>'
                     '<pivotCache cacheId="1" r:id="r2"/><pivotCache cacheId="2" r:id="r3"/>'
                     '</pivotCaches></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(*links))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetViews><sheetView workbookViewId="0"/>'
                     f'</sheetViews><sheetData>{sheet_data(repeats)}</sheetData></worksheet>')
        out.writestr('xl/_rels/s.xml.rels', relations(('pivotTable', 'p1.xml'), ('pivotTable', 'p2.xml')))
        for i, (location, source) in enumerate([('A1:D4', f'R1:T{1 + 4 * repeats}'), ('F1:I4', 'V1:X5')], 1):
            out.writestr(f'xl/_rels/p{i}.xml.rels', relations(('pivotCacheDefinition', f'cache{i}.xml')))
            owner = source_sheet if i == 1 else "S"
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
                         f'<worksheetSource ref="{source}" sheet="{owner}"/></cacheSource>'
                         f'<cacheFields count="3">{fields}<cacheField name="Sales"/></cacheFields>'
                         '</pivotCacheDefinition>')
            out.writestr(f'xl/p{i}.xml',
                         f'<pivotTableDefinition {spaces} name="P{i}" cacheId="{i}" dataCaption="Values">'
                         f'<location ref="{location}" firstHeaderRow="1" firstDataRow="1" firstDataCol="1"/>'
                         f'<pivotFields count="3">{pivots}<pivotField dataField="1"/></pivotFields>{axes}'
                         f'<dataFields count="1"><dataField name="Sum of Sales" fld="2" subtotal="{subtotal}"/>'
                         '</dataFields></pivotTableDefinition>')


NS = '{https://ziran-lang.org/spreadsheet/pivots/1}'


def verify_parts(tool, path):
    assert subprocess.check_output([tool, path, '--refuse-gnumeric']) == b'refused gnumeric\n'
    saved = path.with_suffix('.ods')
    subprocess.run([tool, path, saved, 'ods'], check=True, stdout=subprocess.DEVNULL)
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
    with zipfile.ZipFile(saved) as package:
        xml = package.read('content.xml')

    def write_changed(target, data):
        with zipfile.ZipFile(saved) as src, zipfile.ZipFile(target, 'w') as out:
            for name in src.namelist():
                out.writestr(name, data if name == 'content.xml' else src.read(name))

    for before, after in [(b'ref="F1:I4"', b'ref="F1:I3"'),
                          (b'&lt;field x="0"', b'&lt;field x="999"'),
                          (b'&lt;pivotTableDefinition ', b'&lt;other ')]:
        changed = xml.replace(before, after, 1)
        assert changed != xml
        damaged = saved.with_name('damaged.ods')
        write_changed(damaged, changed)
        assert subprocess.check_output([tool, damaged, '--omissions']) == b'pivotTable\n'
        script = damaged.with_suffix('.txt')
        script.write_text(f'open {damaged.name}\nP6\t#REF!\nP1\t100\nsave ods\n'
                          'P6\t#REF!\nset D4\t130\nP1\t130\n')
        subprocess.run([steps, script], check=True)

    # Unknown cache values and subtotal overrides must not be used for a
    # refresh. A separate, complete pivot on the same sheet stays live.
    for before, after in [(b'&lt;s v="South"', b'&lt;n v="bad"'),
                          (b'&lt;i t="grand"', b'&lt;i t="invalid"'),
                          (b'subtotal="sum"', b'subtotal="sum" showDataAs="percent"')]:
        changed = xml.replace(before, after, 1)
        assert changed != xml
        damaged = saved.with_name('partial.ods')
        write_changed(damaged, changed)
        assert subprocess.check_output([tool, damaged, '--omissions']) == b'pivotTable\n'
        script = damaged.with_suffix('.txt')
        script.write_text(f'open {damaged.name}\nset X3\t999\nI4\t1000\nset T3\t35\nP1\t115\n'
                          'save ods\nset X3\t700\nI4\t1000\nset T3\t39\nP1\t119\n')
        subprocess.run([steps, script], check=True)


def check_refresh(steps, path):
    script = path.with_suffix('.txt')
    script.write_text(f"""open {path.name}
set Q1	=D4*2
Q1	200
set T3	37
C2	37
P5	37
D2	47
C4	77
D4	117
Q1	234
P1	117
P2	117
P3	70
P4	77
P6	1000
N4	100
undo
T3	20
P1	100
Q1	200
copy T5	T3
P5	40
P1	120
undo
set T3	=Q2+7
P1	87
set Q2	30
P1	117
refuse gnumeric
save ods
P1	117
Q1	234
T3	37
set Q2	40
P5	47
P1	127
set R3	South
D2	10
D3	117
C3	87
C2\t
P5	#REF!
P1	127
undo
P5	47
set T3\t
P1	80
undo
set T3	=1/0
P1	#DIV/0!
P3	70
undo
P1	127
duplicate S	Copy
set Copy!T3	12
Copy!P1	92
P1	127
rename S	Data
rows 1 2
save ods
Data!P3	127
set Data!T5	17
Data!P3	97
Copy!P1	92
set Copy!T3	24
Copy!P1	104
Data!P3	97
""")
    subprocess.run([steps, script], check=True)


def check_sources(tool, steps, folder):
    path = folder / 'cross.xlsx'
    script = path.with_suffix('.txt')
    write_book(path, True, 'present', source_sheet='Inputs')
    script.write_text(f"""open {path.name}
set T3	55
P1	100
set Inputs!T3	37
P1	117
undo
P1	100
rename Inputs	Records
save ods
set Records!T3	27
P1	107
duplicate S	Other
set Records!T3	29
P1	109
Other!P1	109
drop Records
duplicate S	Records
refuse gnumeric
save ods
set Records!T3	99
P1	109
Other!P1	109
""")
    subprocess.run([steps, script], check=True)
    for options in [dict(source_sheet='Missing'), dict(subtotal='other')]:
        write_book(path, False, **options)
        for doc in [path, verify_parts(tool, path)]:
            assert subprocess.check_output([tool, doc, '--omissions']) == b'pivotTable\n'
    # Source data after the edit is 10, 20, 30, 20. Check the aggregates
    # against direct arithmetic, including sample and population divisors.
    for subtotal, wanted in [('sum', 80), ('count', 4), ('countNums', 4), ('average', 20),
                             ('min', 10), ('max', 30), ('product', 120000), ('var', 200 / 3),
                             ('varp', 50), ('stdDev', (200 / 3)**0.5), ('stdDevp', 50**0.5)]:
        write_book(path, False, subtotal=subtotal)
        script.write_text(f'open {path.name}\nset T5\t20\nset Q1\t=ROUND(P1*1000,0)\n'
                          f'Q1\t{round(wanted * 1000)}\nsave ods\nQ1\t{round(wanted * 1000)}\n')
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
            check_refresh(steps, path)
            warnings = subprocess.check_output([tool, path, '--omissions'], text=True).splitlines()
            assert warnings == [], (path.name, warnings)
            checks = ''.join(f'P{n}\t{value}\n' for n, (_, value) in enumerate(CASES, 1))
            saved = verify_parts(tool, path)
            assert subprocess.check_output([tool, saved, '--omissions']) == b''
            script.write_text(f'open {saved.name}\n' + checks + f"""set D4	120
P1	120
P6	1000
undo
set C2	47
P5	47
refuse gnumeric
save ods
P5	47
duplicate S	Copy
set Copy!I4	999
save ods
Copy!P6	999
Copy!P14	999
P6	1000
rows 1 2
refuse gnumeric
save ods
P3	100
P7	47
set D6	123
P3	123
undo
P3	100
columns 2 -1
save ods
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

        check_damaged(tool, steps, path.with_suffix('.ods'))
        check_report(pathlib.Path(directory), steps)
        check_modes(pathlib.Path(directory), steps, tool)
        check_sources(tool, steps, pathlib.Path(directory))
        for problem in ('missing', 'short', 'external'):
            path = pathlib.Path(directory) / f'{problem}.xlsx'
            write_book(path, False, problem)
            for doc in [path, verify_parts(tool, path)]:
                assert subprocess.check_output([tool, doc, '--omissions'], text=True) == 'pivotTable\n'


if __name__ == '__main__':
    tool, steps = run.build([run.HERE / 'files.c', run.HERE / 'steps.c'])
    check(tool, steps)
    print('Pivot round trips and incomplete-cache diagnostics passed')
