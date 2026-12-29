"""Shared-string import and fresh inline XLSX export with matching order data."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from time import process_time_ns
from xml.sax.saxutils import escape
from zipfile import ZipFile, ZIP_DEFLATED

import openpyxl

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import run

MAIN = 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'
REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'


def fixture(rows):
    # Supply the shared-string parts directly. openpyxl normally writes inline text.
    strings = {}
    body = []
    for i, row in enumerate(rows, 1):
        cells = ''.join(f'<c r="{col}{i}" t="s"><v>{strings.setdefault(s, len(strings))}</v></c>'
                        for col, s in zip('ABCDE', row))
        body.append(f'<row r="{i}">{cells}</row>')
    items = ''.join(f'<si><t xml:space="preserve">{escape(s)}</t></si>' for s in strings)
    book = openpyxl.Workbook()
    book.active.title = 'Orders'
    base, result = BytesIO(), BytesIO()
    book.save(base)
    with ZipFile(base) as src, ZipFile(result, 'w', ZIP_DEFLATED) as dst:
        for name in src.namelist():
            data = src.read(name).decode()
            if name == 'xl/worksheets/sheet1.xml':
                data = f'<worksheet xmlns="{MAIN}"><sheetData>{"".join(body)}</sheetData></worksheet>'
            elif name == 'xl/_rels/workbook.xml.rels':
                data = data.replace('</Relationships>', f'<Relationship Id="sst" Type="{REL}/sharedStrings" Target="sharedStrings.xml"/></Relationships>')
            elif name == '[Content_Types].xml':
                data = data.replace('</Types>', '<Override PartName="/xl/sharedStrings.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml"/></Types>')
            dst.writestr(name, data)
        dst.writestr('xl/sharedStrings.xml', f'<sst xmlns="{MAIN}" count="{5*len(rows)}" uniqueCount="{len(strings)}">{items}</sst>')
    return result.getvalue()


def check(book, rows):
    assert book.sheetnames == ['Orders'] and list(book.active.values) == rows
    book.close()


def compare(folder, tools, count):
    rows = [(f'Order-{i:06}', f'Café & tea <{i%73}>', 'South' if i % 2 else 'North',
             ' Awaiting delivery ' if i % 3 else 'Stock\nchecked',
             'Standard delivery within five business days') for i in range(count)]
    source, saved = folder / 'shared.xlsx', folder / 'fresh.xlsx'
    data = fixture(rows)
    source.write_bytes(data)
    samples = {tool: [] for tool in tools}
    reference = None
    for tool in (*tools, *reversed(tools)) * 3:
        lines = subprocess.check_output([tool, source, saved, str(count)], text=True).splitlines()
        assert len(lines) == 7
        samples[tool].extend(tuple(map(float, line.split())) for line in lines)
        if reference is None:
            reference = saved.read_bytes()
        assert reference == saved.read_bytes()
    check(openpyxl.load_workbook(saved), rows)
    with ZipFile(saved) as archive:
        assert archive.testzip() is None and 'xl/sharedStrings.xml' not in archive.namelist()
        assert archive.read('xl/worksheets/sheet1.xml').count(b't="inlineStr"') == 5 * count
    print(count, 'rows', len(reference), 'bytes', sha256(reference).hexdigest())
    for tool, times in samples.items():
        print(tool.name, 'open read parse save zip serialize (us)', *map(median, zip(*times)))
    fresh = openpyxl.Workbook()
    fresh.active.title = 'Orders'
    for row in rows:
        fresh.active.append(row)
    times = []
    for _ in range(8):
        src, dst = BytesIO(data), BytesIO()
        start = process_time_ns()
        book = openpyxl.load_workbook(src)
        opened = process_time_ns()
        fresh.save(dst)
        end = process_time_ns()
        times.append(((opened - start) / 1000, (end - opened) / 1000))
        check(book, rows)
        check(openpyxl.load_workbook(dst), rows)
    print('openpyxl', openpyxl.__version__, 'open save (us)', *map(median, zip(*times[1:])))


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    flags = ['cc', '-std=c99', '-O2']
    units = ['xlsx.c', 'xlsx_write.c']
    common = folder / 'common.o'
    wraps = ['-Wl,--wrap=' + name for name in ('workbook_read_xlsx', 'ziran_zip_read', 'ziran_zip_add')]
    archive = folder / 'archive.o'
    zip_units = [run.ZIP / 'archive.c', run.ZIP / 'build.c']
    subprocess.run([*flags, '-r', '-nostdlib', *zip_units, '-o', archive], check=True)
    subprocess.run([*flags, '-r', '-nostdlib', HERE / 'strings.c',
                    *(p for p in run.SOURCES if p.name not in units and p not in zip_units),
                    '-o', common], check=True)
    tools = [folder / 'baseline', folder / 'current']
    for tool in tools:
        objects = []
        for name in units:
            source = (subprocess.check_output(['git', 'show', '0401a3e:' + name], cwd=run.ROOT)
                      if tool == tools[0] else (run.ROOT / name).read_bytes())
            objects.append(folder / (name + '.o'))
            subprocess.run([*flags, '-I', run.ROOT, '-x', 'c', '-c', '-', '-o', objects[-1]],
                           input=source, check=True)
        subprocess.run([*flags, *wraps, common, archive, *objects, '-lm', '-o', tool], check=True)
    for count in (400, 4000):
        compare(folder, tools, count)
