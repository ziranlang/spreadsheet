"""Check workbook package lookup and measure it separately from whole XLSX open."""
from pathlib import Path
from statistics import median
import subprocess
import tempfile
from zipfile import ZipFile

import openpyxl

from construction import build, run


def main():
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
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
