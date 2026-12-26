"""Exercise real XLSX output with the engine and an independent file reader."""
import pathlib
import subprocess
import tempfile
import zipfile
import openpyxl
import run

exe, = run.build([run.HERE / 'xlsx_write.c'])
with tempfile.TemporaryDirectory() as folder:
    path = pathlib.Path(folder) / 'output.xlsx'
    subprocess.run([exe, path], check=True)
    with zipfile.ZipFile(path) as archive:
        assert archive.testzip() is None
    book = openpyxl.load_workbook(path)
    assert book.sheetnames == ['A & B', 'Übersicht']
    sheet = book.worksheets[0]
    assert sheet['A1'].value == 3.25 and sheet['A2'].value == 5
    assert sheet['B1'].value == '=SUM(A1:A2)'
    assert sheet['C1'].data_type == 's' and sheet['C1'].value == '=1+2'
    assert sheet['D1'].value is True and sheet['E1'].value == '  <Ü> & 🍎\n '
    assert 'A4:C4' in sheet.merged_cells
    assert book.worksheets[1].sheet_state == 'hidden'
    assert book.worksheets[1]['B2'].value == "='A & B'!B1*2"
    print('XLSX write, reopen, edit, refusal and independent read passed')
