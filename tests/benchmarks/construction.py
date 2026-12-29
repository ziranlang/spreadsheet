"""Compare workbook construction against a pinned source unit in this checkout."""
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import run


def build(folder, driver, revision, units, intermediate=None):
    flags = ['cc', '-std=c99', '-O2']
    common = folder / 'common.o'
    subprocess.run([*flags, '-r', '-nostdlib', HERE / driver,
                    *(p for p in run.SOURCES if p not in units), '-o', common], check=True)
    revisions = {'baseline': revision, **(intermediate or {}), 'current': None}
    tools = [folder / name for name in revisions]
    for tool in tools:
        source_revision = revisions[tool.name]
        objects = []
        for unit in units:
            source = (subprocess.check_output(['git', 'show', source_revision + ':' + unit.name], cwd=run.ROOT)
                      if source_revision else unit.read_bytes())
            objects.append(folder / (unit.name + '.o'))
            subprocess.run([*flags, '-I', run.ROOT, '-x', 'c', '-c', '-', '-o', objects[-1]],
                           input=source, check=True)
        subprocess.run([*flags, common, *objects, '-lm', '-o', tool], check=True)
    return tools


def check_merges(path, count):
    with ZipFile(path) as archive:
        sheet = ET.fromstring(archive.read('xl/worksheets/sheet1.xml'))
    assert [item.get('ref') for item in sheet.findall('.//{*}mergeCell')] == [
        f'A{i}:D{i}' for i in range(1, 2 * count, 2)]
    rows = sheet.findall('.//{*}row')
    assert len(rows) == 2 * count
    for i in range(count):
        assert list(rows[2*i].itertext()) == [f'Section {i+1}']
        assert list(rows[2*i+1].itertext()) == ['Amount', '42']


def compare(tools, count, path, verify, *args, rotate=False):
    times = {tool: [] for tool in tools}
    reference = None
    schedule = []
    for i in range(len(tools) if rotate else 1):
        order = tools[i:] + tools[:i]
        schedule.extend(order + order[::-1])
    for tool in schedule:
        lines = subprocess.check_output([tool, str(count), path, *args], text=True).splitlines()
        assert len(lines) == 4
        times[tool].extend(tuple(map(float, line.split())) for line in lines)
        if reference is None:
            reference = path.read_bytes()
        assert reference == path.read_bytes()
    verify(path, count)
    for tool, samples in times.items():
        print(count, tool.name, *map(median, zip(*samples)), len(reference), 'bytes')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        tools = build(folder, 'merges.c', '8cb0b40', [run.ROOT / 'document.c'])
        print('sections build_us merge_us')
        for count in (1000, 5000, 15000):
            compare(tools, count, folder / 'sections.xlsx', check_merges)
        subprocess.run([tools[1]], check=True)
