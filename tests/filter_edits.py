"""Edit filtered synthetic worksheets before and after both save formats."""
import pathlib
import subprocess
import tempfile
import zipfile

import hostile
import run

criteria = [
    '<filters blank="1"><filter val="10"/><filter val="20"/><filter val="50"/></filters>',
    '<customFilters and="1"><customFilter operator="greaterThan" val="5"/>'
    '<customFilter operator="lessThan" val="25"/></customFilters>',
    '<top10 top="0" val="2"/>',
    '<customFilters><customFilter val="?é*"/></customFilters>',
]

if __name__ == '__main__':
    tool, = run.build([run.HERE / 'filter_edits.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / 'filtered.xlsx'
        for mode, rule in enumerate(criteria):
            data = '<sheetData>'
            for i, x in enumerate([10, 20, 30, 40], 2):
                hidden = ' hidden="1"' if i >= 4 else ''
                cell = (f'<c r="A{i}"><v>{x}</v></c>' if mode != 3 else
                        f'<c r="A{i}" t="inlineStr"><is><t>{"déjà" if i < 4 else "xyz"}</t></is></c>')
                data += f'<row r="{i}"{hidden}>{cell}</row>'
            data += ('</sheetData><autoFilter ref="A1:A5"><filterColumn colId="0">'
                     + rule + '</filterColumn></autoFilter>')
            with zipfile.ZipFile(path, 'w') as archive:
                for name, content in hostile.xlsx(data).items():
                    archive.writestr(name, content)
            subprocess.run([tool, path, str(mode)], check=True)
    print('Filter transitions, rank ties, paste, manual hiding and undo passed')
