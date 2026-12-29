"""Measure creation and first calculation of a named price list."""
from pathlib import Path
import subprocess
import tempfile
import sys
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from construction import build, compare, run


update = sys.argv[1:] == ['update']
assert not sys.argv[1:] or update


def check_names(path, count):
    with ZipFile(path) as archive:
        root = ET.fromstring(archive.read('content.xml'))
    table = '{urn:oasis:names:tc:opendocument:xmlns:table:1.0}'
    office = '{urn:oasis:names:tc:opendocument:xmlns:office:1.0}'
    names = root.findall('.//' + table + 'named-expression')
    assert [(item.get(table + 'name'), item.get(table + 'expression')) for item in names] == [
        (f'Price_{j:05}', f'of:={j+1+update}') for j in (i * 37 % count for i in range(count))]
    cells = [c for c in root.iter(table + 'table-cell') if table + 'formula' in c.attrib]
    assert len(cells) == count
    for i, cell in enumerate(cells):
        assert cell.get(table + 'formula') == f'of:=price_{i:05}*2'
        assert float(cell.get(office + 'value')) == (i + 1 + update) * 2


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    tools = build(folder, 'price_names.c', '2013527' if update else '6f84c84',
                  [run.ROOT / 'document.c', run.ROOT / 'links.c'])
    print('names total_us define_us populate_us evaluate_us')
    for tool in tools:
        subprocess.run([tool], check=True)
    for count in ((100, 500, 2000, 5000) if update else (100, 500, 2000)):
        compare(tools, count, folder / 'prices.ods', check_names, *sys.argv[1:])
