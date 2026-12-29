"""Check workbook package lookup and measure it separately from whole XLSX open."""
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from zipfile import ZipFile

import openpyxl

from construction import build, run


def edited(folder):
    tools = build(folder, 'parts.c', 'c25175380cad76310b1d4c3c54866fa877768046',
                  [run.ROOT / 'xlsx_write.c'])
    source, saved = folder / 'source.xlsx', folder / 'saved.xlsx'
    for count, parts in [(2, 10), (2, 1024), (256, 1024)]:
        book = openpyxl.Workbook(write_only=True)
        for i in range(count):
            book.create_sheet(f'Page {i+1}').append([i+1])
        book.save(source)
        with ZipFile(source, 'a') as archive:
            for i in range(len(archive.namelist()), parts):
                archive.writestr(f'xl/media/image{i}.bin', str(i))
        times = {tool: [] for tool in tools}
        reference = None
        for tool in tools + tools[::-1]:
            output = subprocess.check_output([tool, source, str(count), saved], text=True)
            times[tool].extend(map(float, output.splitlines()))
            if reference is None:
                reference = saved.read_bytes()
            assert saved.read_bytes() == reference
        with ZipFile(source) as src, ZipFile(saved) as dst:
            assert len(src.namelist()) == parts and src.namelist() == dst.namelist()
            for name in src.namelist():
                expected = src.read(name)
                if name == f'xl/worksheets/sheet{count}.xml':
                    expected = expected.replace(f'<v>{count}</v>'.encode(), b'<v>1234</v>')
                assert dst.read(name) == expected, name
        check = openpyxl.load_workbook(saved, read_only=True)
        assert [page['A1'].value for page in check] == [*range(1, count), 1234]
        check.close()
        for tool, rows in times.items():
            assert len(rows) == 18
            print(count, 'sheets', parts, 'parts', tool.name, 'save_us', median(rows))


def main():
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        if sys.argv[1:] == ['--save']:
            return edited(folder)
        tools = build(folder, 'parts.c', '1204766ab117f6e9c810a47c7b8568f149bb9caf', [run.ROOT / 'files.c'])
        aliases = folder / 'aliases.zip'
        with ZipFile(aliases, 'w') as archive:
            archive.writestr('XL/Sheet.xml', 'first')
            for i in reversed(range(1021)):
                archive.writestr(f'xl/media/image{i}.bin', str(i))
            archive.writestr('Pictures/é.png', 'picture')
            archive.writestr('xl/sheet.xml', 'second')
        for tool in tools:
            subprocess.run([tool, aliases, '0'], check=True)
        print('1024 parts, aliases, missing names and Unicode passed')
        for count in (2, 64, 256):
            book = openpyxl.Workbook(write_only=True)
            for i in range(count):
                book.create_sheet(f'Page {i+1}').append([i+1])
            path = folder / 'sheets.xlsx'
            book.save(path)
            samples = {tool: [] for tool in tools}
            for tool in tools + tools[::-1] + tools[::-1] + tools:
                output = subprocess.check_output([tool, path, str(count)], text=True)
                samples[tool].extend(tuple(map(float, row.split())) for row in output.splitlines())
            for tool, rows in samples.items():
                assert len(rows) == 36
                print(count, tool.name, 'package_us open_us', *map(median, zip(*rows)))


if __name__ == '__main__':
    main()
