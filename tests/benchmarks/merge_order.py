"""Compare merged report headings in different construction orders."""
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from construction import build, compare, run


def verify(path, count):
    with ZipFile(path) as archive:
        sheet = ET.fromstring(archive.read('xl/worksheets/sheet1.xml'))
    tall = path.stem == 'tall'
    refs = [f'A1:A{2*count+1}'] if tall else []
    refs.extend(f'B{i}:E{i}' for i in range(2, count*2+1, 2))
    assert [m.get('ref') for m in sheet.findall('.//{*}mergeCell')] == refs
    cells = {c.get('r'): ''.join(c.itertext()) for c in sheet.iter() if c.tag.endswith('}c')}
    if tall:
        assert cells.pop('A1') == 'Region'
    for i in range(count):
        assert cells.pop(f'B{2*i+2}') == f'Section {i+1}'
        assert cells.pop(f'C{2*i+3}') == '42'
    assert not cells


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        tools = build(folder, 'merge_order.c', '9e59023', [run.ROOT / 'document.c'],
                      {'blocks': '1ed8ae7'})
        for tool in tools:
            subprocess.run([tool], check=True)
        for mode in ('ordered', 'tall', 'reverse', 'shuffled'):
            print(mode, 'sections total_us merge_us lookup_us')
            counts = (1000, 10000) if mode == 'tall' else (1000, 10000, 25000)
            for count in counts:
                compare(tools, count, folder / f'{mode}.xlsx', verify, mode, rotate=True)
