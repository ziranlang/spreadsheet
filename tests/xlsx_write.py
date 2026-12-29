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
    for address in ('Z10', 'AA10', 'ZZ100', 'AAA100', 'XFD1048576'):
        assert sheet[address].value == address.rstrip('0123456789')
    assert 'A4:C4' in sheet.merged_cells
    assert book.worksheets[1].sheet_state == 'hidden'
    assert book.worksheets[1]['B2'].value == "='A & B'!B1*2"
    print('XLSX write, reopen, edit, refusal and independent read passed')

    source = pathlib.Path(folder) / 'foreign.xlsx'
    external = openpyxl.Workbook()
    first = external.active
    first.append([7, 'old', '=A1*2'])
    first['A1'].font = openpyxl.styles.Font(bold=True)
    first['B1'].comment = openpyxl.comments.Comment('keep me', 'Tester')
    external.create_sheet('Other')['A1'] = True
    external.save(source)
    with zipfile.ZipFile(source, 'a') as archive:
        archive.writestr('customXml/item1.xml', b'<custom>opaque</custom>')
        archive.writestr('xl/media/blob.bin', bytes(range(256)))
    subprocess.run([exe, source, path, 'edit'], check=True)
    with zipfile.ZipFile(source) as original, zipfile.ZipFile(path) as saved:
        assert saved.testzip() is None and original.namelist() == saved.namelist()
        for name in original.namelist():
            expected = original.read(name)
            if name == 'xl/worksheets/sheet1.xml':
                expected = expected.replace(b'<v>7</v>', b'<v>42</v>').replace(
                    b'<t>old</t>', b'<t>new &amp; &lt;text&gt;</t>')
            if name == 'xl/worksheets/sheet2.xml':
                expected = expected.replace(b'<v>1</v>', b'<v>0</v>')
            assert saved.read(name) == expected, name
    check = openpyxl.load_workbook(path)
    assert check.active['A1'].font.bold and check.active['A1'].value == 42
    assert check.active['B1'].comment.text == 'keep me'
    assert check.active['B1'].value == 'new & <text>'
    assert check['Other']['A1'].value is False
    for case in ('signed', 'cache', 'comment', 'ambiguous', 'unicode'):
        unsafe = pathlib.Path(folder) / (case + '.xlsx')
        with zipfile.ZipFile(source) as src, zipfile.ZipFile(unsafe, 'w') as dst:
            for name in src.namelist():
                payload = src.read(name)
                if case == 'cache' and name == 'xl/worksheets/sheet1.xml':
                    assert b'</f><v></v>' in payload
                    payload = payload.replace(b'</f><v></v>', b'</f><v>14</v>')
                info = zipfile.ZipInfo(name)
                if case == 'comment':
                    info.comment = b'keep'
                dst.writestr(info, payload)
            if case == 'signed':
                dst.writestr('_xmlsignatures/sig1.xml', '<Signature/>')
            if case == 'ambiguous':
                dst.writestr('xl/media/BLOB.bin', b'other')
            if case == 'unicode':
                dst.writestr('xl/media/Épreuve.png', b'first')
                dst.writestr('XL/MEDIA/épreuve.PNG', b'other')
        subprocess.run([exe, unsafe, path, 'refuse'], check=True)
    print('External XLSX scalar edits, byte-preserved parts and refusals passed')
