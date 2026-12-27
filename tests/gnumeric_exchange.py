"""Check both directions with the installed Gnumeric converter on synthetic cells."""
import csv
import gzip
import os
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET

import run

NS = 'http://www.gnumeric.org/v10.dtd'
source = f'''<?xml version="1.0" encoding="UTF-8"?>
<gnm:Workbook xmlns:gnm="{NS}"><gnm:Sheets><gnm:Sheet>
<gnm:Name>Orders</gnm:Name><gnm:Cells>
<gnm:Cell Row="0" Col="0" ValueType="40">12</gnm:Cell>
<gnm:Cell Row="1" Col="0" ValueType="40">3</gnm:Cell>
<gnm:Cell Row="0" Col="1" ExprID="1">=A1*2</gnm:Cell>
<gnm:Cell Row="1" Col="1" ExprID="1"/>
<gnm:Cell Row="0" Col="2" ValueType="60">=A1*2</gnm:Cell>
<gnm:Cell Row="1" Col="2" ValueType="60">Käse</gnm:Cell>
</gnm:Cells><gnm:SheetLayout TopLeft="A1"/></gnm:Sheet></gnm:Sheets>
<gnm:UIData SelectedTab="0"/></gnm:Workbook>'''


def convert(*args):
    subprocess.run(['ssconvert', '--recalc', *args], check=True, timeout=15,
                   env={**os.environ, 'LC_ALL': 'C.UTF-8'})


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'input.gnumeric'
        path.write_text(source)
        saved, returned = path.with_name('saved.gnumeric'), path.with_name('returned.gnumeric')
        csv_path = path.with_suffix('.csv')
        for original, expected in [(path, '24'), (returned, '50')]:
            subprocess.run([tool, original, saved, 'gnumeric'], check=True, stdout=subprocess.DEVNULL)
            data = gzip.decompress(saved.read_bytes())
            assert ET.fromstring(data).tag == f'{{{NS}}}Workbook'
            for item in (b'gnm:Version', b'ziran-lang.org/', b'ResultInputs=', b'ArrayResult', b' Result='):
                assert item not in data, item
            convert(saved, csv_path)
            with csv_path.open() as stream:
                rows = list(csv.reader(stream))
            assert rows == [['12' if original == path else '25', expected, '=A1*2'],
                            ['3', '6', 'Käse']], rows
            if original == path:
                convert('--set', 'A1=25', saved, returned)
    print('Gnumeric XML, shared formulas, literal text and ssconvert edits passed')
