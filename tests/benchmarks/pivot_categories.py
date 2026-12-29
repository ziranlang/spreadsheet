"""Compare source edits as the number of distinct pivot labels grows."""
from pathlib import Path
from statistics import median
import subprocess
import tempfile
from zipfile import ZipFile

from construction import build, run
from omissions import OFFICE, SHEET, relations
from pivot_layouts import cell


def write_sheet(out, data):
    ns = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
    out.writestr('xl/workbook.xml', f'<workbook {ns}><sheets><sheet name="S" sheetId="1" r:id="r1"/>'
                 '</sheets><pivotCaches><pivotCache cacheId="1" r:id="r2"/></pivotCaches></workbook>')
    out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml'), ('pivotCacheDefinition', 'cache.xml')))
    out.writestr('xl/s.xml', f'<worksheet {ns}><sheetData>{"".join(data)}</sheetData></worksheet>')
    out.writestr('xl/_rels/s.xml.rels', relations(('pivotTable', 'p.xml')))
    out.writestr('xl/_rels/p.xml.rels', relations(('pivotCacheDefinition', 'cache.xml')))
    return ns


def fixture(path, count, repeats):
    # Source order, cache order and displayed order are deliberately different.
    labels = [f'Région {i:05}' for i in range(count)]
    rows = [('Region', 'Total', 'Region', 'Sales')]
    for i in range(count * repeats):
        key = i * 13 % count
        rows.append((labels[i], repeats, labels[key].upper(), 1) if i < count else
                    (None, None, labels[key].upper(), 1))
    rows[count + 1] = ('Grand Total', count * repeats, *rows[count + 1][2:])
    data = []
    for i, row in enumerate(rows, 1):
        cells = ''.join(cell(f'{col}{i}', value) for col, value in zip('ABDE', row) if value is not None)
        data.append(f'<row r="{i}">{cells}</row>')
    shared = ''.join(f'<s v="{label}"/>' for label in reversed(labels))
    items = ''.join(f'<item x="{i}"/>' for i in range(count))
    entries = ''.join(f'<i><x v="{i}"/></i>' for i in reversed(range(count)))
    with ZipFile(path, 'w') as out:
        ns = write_sheet(out, data)
        out.writestr('xl/cache.xml', f'<pivotCacheDefinition {ns} saveData="0"><cacheSource type="worksheet">'
                     f'<worksheetSource ref="D1:E{len(rows)}" sheet="S"/></cacheSource><cacheFields count="2">'
                     f'<cacheField name="Region"><sharedItems>{shared}</sharedItems></cacheField>'
                     '<cacheField name="Sales"/></cacheFields></pivotCacheDefinition>')
        out.writestr('xl/p.xml', f'<pivotTableDefinition {ns} name="Report" cacheId="1" dataCaption="Values">'
                     f'<location ref="A1:B{count+2}" firstHeaderRow="1" firstDataRow="1" firstDataCol="1"/>'
                     f'<pivotFields count="2"><pivotField axis="axisRow"><items>{items}</items></pivotField>'
                     '<pivotField dataField="1"/></pivotFields><rowFields count="1"><field x="0"/></rowFields>'
                     f'<rowItems count="{count+1}">{entries}<i t="grand"><x/></i></rowItems>'
                     '<dataFields count="1"><dataField name="Total" fld="1" subtotal="sum"/></dataFields>'
                     '</pivotTableDefinition>')


def nested(path, groups, width, repeats):
    # Each group has a full run of details and one subtotal. A repeated
    # parent index uses the XLSX shorthand, with separate Sum and Count columns.
    count = groups * width
    headings = ('Group', 'Total', 'Orders', 'Group', 'Category', 'Sales')
    grid = [headings[:3]]
    entries = []
    for group in range(groups):
        for item in range(width):
            grid.append((item, repeats, repeats))
            entries.append(f'<i r="1"><x v="{item}"/></i>' if item else
                           f'<i><x v="{group}"/><x/></i>')
        entries.append(f'<i t="default"><x v="{group}"/></i>')
        grid.append((f'Group {group}', width * repeats, width * repeats))
    entries.append('<i t="grand"><x/></i>')
    grid.append(('Grand Total', count * repeats, count * repeats))
    data = []
    for i in range(count * repeats + 1):
        key = (i - 1) * 13 % count
        source = (key // width, key % width, 1) if i else headings[3:]
        row = (grid[i] if i < len(grid) else (None,) * 3) + source
        cells = ''.join(cell(f'{col}{i+1}', v) for col, v in zip('ABCDEF', row) if v is not None)
        data.append(f'<row r="{i+1}">{cells}</row>')
    fields, items = [], []
    for label, size in [('Group', groups), ('Category', width)]:
        values = ''.join(f'<n v="{i}"/>' for i in range(size))
        fields.append(f'<cacheField name="{label}"><sharedItems>{values}</sharedItems></cacheField>')
        indices = ''.join(f'<item x="{i}"/>' for i in range(size))
        items.append(f'<pivotField axis="axisRow"><items>{indices}</items></pivotField>')
    with ZipFile(path, 'w') as out:
        ns = write_sheet(out, data)
        out.writestr('xl/cache.xml', f'<pivotCacheDefinition {ns} saveData="0"><cacheSource type="worksheet">'
                     f'<worksheetSource ref="D1:F{len(data)}" sheet="S"/></cacheSource><cacheFields count="3">'
                     f'{"".join(fields)}<cacheField name="Sales"/></cacheFields></pivotCacheDefinition>')
        out.writestr('xl/p.xml', f'<pivotTableDefinition {ns} name="Report" cacheId="1" dataCaption="Values">'
                     f'<location ref="A1:C{len(grid)}" firstHeaderRow="1" firstDataRow="1" firstDataCol="1"/>'
                     f'<pivotFields count="3">{"".join(items)}<pivotField dataField="1"/></pivotFields>'
                     '<rowFields count="2"><field x="0"/><field x="1"/></rowFields>'
                     f'<rowItems count="{len(entries)}">{"".join(entries)}</rowItems>'
                     '<colFields count="1"><field x="-2"/></colFields>'
                     '<colItems count="2"><i><x/></i><i i="1"><x v="1"/></i></colItems>'
                     '<dataFields count="2"><dataField name="Total" fld="2" subtotal="sum"/>'
                     '<dataField name="Orders" fld="2" subtotal="count"/></dataFields></pivotTableDefinition>')


def measure(tools, path, mode, first, second):
    timings = {tool: [] for tool in tools}
    for tool in tools + tools[::-1]:
        results = subprocess.check_output([tool, path, mode, str(first), str(second)], text=True)
        timings[tool].extend(map(float, results.splitlines()[1:]))
    before, after = [median(timings[tool]) for tool in tools]
    print(first, second, before, after, round(before / after, 2), flush=True)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        tools = build(folder, 'pivots.c', 'b569a059421221dc79cd01be9cdcb96fe40268d1',
                      [run.ROOT / 'pivot_refresh.c'])
        path = folder / 'categories.xlsx'
        print('categories repeats baseline_us current_us speedup')
        for count in (4, 64, 512, 2048):
            repeats = 8192 // count
            fixture(path, count, repeats)
            measure(tools, path, 'categories', count, repeats)
        print('groups width baseline_us current_us speedup')
        for groups, width in ((2, 4), (8, 8), (64, 8), (8, 256), (256, 8)):
            nested(path, groups, width, 8192 // (groups * width))
            measure(tools, path, 'nested', groups, width)
