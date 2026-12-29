"""Generate steps from a private headless LibreOffice Calc session with system Python."""
from pathlib import Path
import subprocess
import tempfile
import time
import uuid

import uno
from com.sun.star.beans import PropertyValue
from com.sun.star.connection import NoConnectException


def connect(pipe):
    ctx = uno.getComponentContext()
    resolver = ctx.ServiceManager.createInstanceWithContext('com.sun.star.bridge.UnoUrlResolver', ctx)
    for _ in range(100):
        try:
            remote = resolver.resolve(f'uno:{pipe};urp;StarOffice.ComponentContext')
            return remote.ServiceManager.createInstanceWithContext('com.sun.star.frame.Desktop', remote)
        except NoConnectException:
            time.sleep(0.1)
    raise TimeoutError('Calc did not start')


def scenario(doc, axis, start, count):
    sheet = doc.Sheets[0]
    sheet.Name = 'Sheet1'
    doc.Sheets.insertNewByName('Review', 1)
    review = doc.Sheets[1]
    print('\nnew\nduplicate Sheet1\tReview')
    for address, value in [('B2', 2), ('C3', 3), ('D4', 5), ('E5', 7), ('F6', 11)]:
        sheet.getCellRangeByName(address).Value = value
        print(f'set {address}\t{value}')
    cells = []

    def put(page, address, formula):
        cell = page.getCellRangeByName(address)
        cell.Formula = formula.replace('!', '.')
        prefix = '' if page == sheet else 'Review!'
        print(f'set {prefix}{address}\t{formula}')
        cells.append((prefix, cell))

    put(sheet, 'H8', '=$B$2+F$6+$F6+G7')
    sheet.copyRange(sheet.getCellRangeByName('I9').CellAddress, cells[-1][1].RangeAddress)
    print('copy H8\tI9')
    cells.append(('', sheet.getCellRangeByName('I9')))
    put(sheet, 'J10', '=SUM($B2:F$6)')
    put(sheet, 'K12', '=SUM($C3:E$5)')
    put(sheet, 'A1', '=SUM(B$2:$F6)')
    put(review, 'B2', '=SUM(Sheet1!$B2:F$6)')
    put(review, 'C3', '=Sheet1!$F$6+Sheet1!B2')
    if axis == 'rows':
        put(sheet, 'H11', '=ROWS(B3:B1000)')
    else:
        # Calc shrinks the far end on an interior deletion, whereas the
        # workbook editor keeps an open interval pinned to the sheet edge.
        put(sheet, 'H11', '=COLUMNS(C2:Z2)' if count < 0 and start > 3 else '=COLUMNS(C2:XFD2)')
    group = sheet.Rows if axis == 'rows' else sheet.Columns
    if count > 0:
        group.insertByIndex(start - 1, count)
    else:
        group.removeByIndex(start - 1, -count)
    print(axis, start, count)
    doc.calculateAll()
    for prefix, cell in cells:
        address = cell.AbsoluteName.split('.')[-1].replace('$', '')
        formula = cell.Formula.replace('Sheet1.', 'Sheet1!')
        assert not cell.Error, (address, formula, cell.String)
        print(f'text {prefix}{address}\t{formula}')
        print(f'{prefix}{address}\t{cell.String}')


with tempfile.TemporaryDirectory() as temp:
    pipe = 'pipe,name=' + uuid.uuid4().hex
    profile = (Path(temp) / 'profile').as_uri()
    with subprocess.Popen(['libreoffice', '--headless', '--norestore', '--nofirststartwizard',
                           '-env:UserInstallation=' + profile,
                           f'--accept={pipe};urp;StarOffice.ComponentContext']) as process:
        try:
            desktop = connect(pipe)
            try:
                print('# Generated with /usr/bin/python3 tests/reference_edits.py')
                for axis in ('rows', 'columns'):
                    for start, count in [(2, 2), (4, 2), (7, 1), (4, -1), (3, -1), (5, -1)]:
                        doc = desktop.loadComponentFromURL('private:factory/scalc', '_blank', 0,
                                                           (PropertyValue('Hidden', 0, True, 0),))
                        try:
                            scenario(doc, axis, start, count)
                        finally:
                            doc.close(True)
            finally:
                desktop.terminate()
        finally:
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.terminate()
