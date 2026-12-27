"""Check the actual formatting after importing overlapping synthetic XLSX rules."""
import gzip
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

import hostile
import run


def regions(tool, parts):
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / 'input.xlsx'
        saved = Path(folder) / 'saved.gnumeric'
        with zipfile.ZipFile(source, 'w') as package:
            for name, text in parts.items():
                # Include the default view so the save/reopen check can compare it.
                if name == 'xl/workbook.xml':
                    text = text.replace('<sheets>', '<bookViews><workbookView/></bookViews><sheets>')
                if name == 'xl/sheet1.xml':
                    text = text.replace('<conditionalFormatting',
                                        '<sheetViews><sheetView workbookViewId="0"/></sheetViews>'
                                        '<sheetData/><conditionalFormatting', 1)
                package.writestr(name, text)
        subprocess.check_output([tool, source, saved, 'gnumeric'])
        root = ET.fromstring(gzip.decompress(saved.read_bytes()))
        return [(int(area.get('startRow')), int(area.get('endRow')),
                 [item.text for item in area.findall('.//{*}Expression0')])
                for area in root.findall('.//{*}StyleRegion')
                if area.find('.//{*}Condition') is not None]


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    nested = regions(tool, hostile.XLSX['rules'])
    assert nested == [(0, 4998, ['A1>1'])], nested[:3]
    alternating = hostile.rule(' '.join(f'A{row}' for row in range(1, 4096, 2)))
    sparse = regions(tool, hostile.xlsx(alternating))
    assert sparse == [(row, row, ['A1>1']) for row in range(0, 4096, 2)], sparse[:3]
    repeated = hostile.rule('A1:A4 A1:A2')
    assert regions(tool, hostile.xlsx(repeated)) == [(0, 3, ['A1>1'])]
    different = hostile.rule('A1:A2').replace('&gt;1', '&gt;2')
    later = hostile.rule('A1:A2').replace('priority="1"', 'priority="2"')
    mixed = regions(tool, hostile.xlsx(later + repeated + different))
    assert mixed == [(0, 1, ['A1>1', 'A1>2', 'A1>1']), (2, 3, ['A1>1'])], mixed
    print('Overlapping ranges, 4,999 nested rules and priority order passed')
