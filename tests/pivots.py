"""Check GETPIVOTDATA against saved pivot results in tiny XLSX packages."""
import pathlib
import subprocess
import tempfile
import zipfile

import run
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
]


def cell(ref, value):
    if isinstance(value, str):
        return f'<c r="{ref}" t="inlineStr"><is><t>{value}</t></is></c>'
    return f'<c r="{ref}"><v>{value}</v></c>'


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


def write_book(path, reverse):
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
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><sheets>'
                     '<sheet name="S" sheetId="1" r:id="r1"/></sheets><pivotCaches>'
                     '<pivotCache cacheId="1" r:id="r2"/><pivotCache cacheId="2" r:id="r3"/>'
                     '</pivotCaches></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml'),
                     ('pivotCacheDefinition', 'cache1.xml'), ('pivotCacheDefinition', 'cache2.xml')))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetData>{sheet_data()}</sheetData></worksheet>')
        out.writestr('xl/_rels/s.xml.rels', relations(('pivotTable', 'p1.xml'), ('pivotTable', 'p2.xml')))
        for i, (location, source) in enumerate([('A1:D4', 'R1:T5'), ('F1:I4', 'V1:X5')], 1):
            out.writestr(f'xl/_rels/p{i}.xml.rels', relations(('pivotCacheDefinition', f'cache{i}.xml')))
            out.writestr(f'xl/cache{i}.xml',
                         f'<pivotCacheDefinition {spaces} saveData="0"><cacheSource type="worksheet">'
                         f'<worksheetSource ref="{source}" sheet="S"/></cacheSource>'
                         f'<cacheFields count="3">{fields}<cacheField name="Sales"/></cacheFields>'
                         '</pivotCacheDefinition>')
            out.writestr(f'xl/p{i}.xml',
                         f'<pivotTableDefinition {spaces} name="P{i}" cacheId="{i}" dataCaption="Values">'
                         f'<location ref="{location}" firstHeaderRow="1" firstDataRow="1" firstDataCol="1"/>'
                         f'<pivotFields count="3">{pivots}<pivotField dataField="1"/></pivotFields>{axes}'
                         '<dataFields count="1"><dataField name="Sum of Sales" fld="2" subtotal="sum"/>'
                         '</dataFields></pivotTableDefinition>')


def check(tool, steps):
    with tempfile.TemporaryDirectory() as directory:
        for reverse in (False, True):
            path = pathlib.Path(directory) / ('reversed.xlsx' if reverse else 'ordered.xlsx')
            write_book(path, reverse)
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
            assert warnings == ['pivotTable'], (path.name, warnings)
            output = subprocess.check_output([tool, path], text=True)
            results = {}
            for line in output.splitlines():
                if line.startswith('cell '):
                    _, row, column, text = line.split(' ', 3)
                    if column == '15':
                        results[int(row)] = text.partition(' -> ')[2]
            for row, (args, expected) in enumerate(CASES):
                assert results.get(row) == expected, (path.name, args, results.get(row), expected)


if __name__ == '__main__':
    tool, steps = run.build([run.HERE / 'files.c', run.HERE / 'steps.c'])
    check(tool, steps)
    print('2 synthetic pivot workbooks passed')
