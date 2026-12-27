"""Build a synthetic Calc pivot with custom subtotals on both axes."""
import csv
from pathlib import Path
import subprocess
import tempfile
import time
import uuid

import run

import uno
from com.sun.star.beans import PropertyValue
from com.sun.star.connection import NoConnectException
from com.sun.star.sheet.DataPilotFieldOrientation import ROW, COLUMN, DATA
from com.sun.star.sheet.GeneralFunction import SUM, AVERAGE, MAX


def prop(name, value):
    return PropertyValue(name, 0, value, 0)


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


def reference(desktop, folder):
    doc = desktop.loadComponentFromURL('private:factory/scalc', '_blank', 0, (prop('Hidden', True),))
    sheet = doc.Sheets[0]
    source = sheet.getCellRangeByName('R1:V6')
    source.DataArray = (('Region', 'City', 'Season', 'Month', 'Sales'),
                        ('North', 'A', 'Spring', 'Apr', 10),
                        ('North', 'A', 'Spring', 'May', 20),
                        ('North', 'B', 'Spring', 'Apr', 30),
                        ('North', 'B', 'Spring', 'May', 40),
                        ('North', 'B', 'Spring', 'May', 50))
    tables = sheet.DataPilotTables
    desc = tables.createDataPilotDescriptor()
    desc.SourceRange = source.RangeAddress
    for i, orientation in enumerate((ROW, ROW, COLUMN, COLUMN, DATA)):
        field = desc.DataPilotFields[i]
        field.Orientation = orientation
        if i in (0, 2):
            field.Subtotals = (SUM, AVERAGE, MAX)
        if i == 4:
            field.Function = SUM
    tables.insertNewByName('Results', sheet.getCellRangeByName('A1').CellAddress, desc)
    path = folder / 'calc.xlsx'
    doc.storeToURL(path.as_uri(), (prop('FilterName', 'Calc MS Excel 2007 XML'),))
    sheet.getCellRangeByName('S6').String = 'C'
    sheet.getCellRangeByName('U6').String = 'Sep'
    sheet.getCellRangeByName('V6').Value = 60
    tables['Results'].refresh()
    expected = sheet.getCellRangeByName('A3:I12').DataArray
    # Every off-diagonal intersection is a real blank, in both directions.
    assert tuple(row[5:8] for row in expected[6:9]) == (
        (160, '', ''), ('', 32, ''), ('', '', 60))
    doc.close(True)
    script = folder / 'reference.txt'
    # One paste grows both axes. An occupied corner must block both moves.
    paste = 'copy X1:Z1\tS6\n'
    text = ('open calc.xlsx\nomissions\nset V6\t60\nE8\t160\nF8\t\nF9\t32\nG10\t60\n'
            'set X1\tC\nset Y1\tSpring\nset Z1\tSep\n')
    for obstacle in ('I12', 'I5', 'B12'):
        text += (f'set {obstacle}\tkeep\n' + paste + 'omissions\tpivotTable\n'
                 f'{obstacle}\tkeep\nH11\t160\nE5\t\nB8\t\nrefuse xlsx\nundo\nundo\nomissions\n')
    # A report repeating outer labels keeps that convention for new siblings.
    text += ('set A7\tNorth\nset D4\tSpring\n' + paste + 'A8\tNorth\nE4\tSpring\n'
             'B8\tC\nE5\tSep\nI12\t160\nundo\nundo\nundo\nH11\t160\nI12\t\n')
    text += paste + 'omissions\nrefuse xlsx\n'
    for fmt in ('ods', 'gnumeric'):
        text += (f'save {fmt}\tresult.{fmt}\nomissions\nrefuse xlsx\n'
                 'set V6\t70\nF9\t170\nG9\t\nF10\t\nG10\t34\nH11\t70\nI12\t170\n'
                 'undo\nI12\t160\n')
    script.write_text(text)
    subprocess.run([steps, script], check=True)
    saved = desktop.loadComponentFromURL((folder / 'result.ods').as_uri(), '_blank', 0,
                                         (prop('Hidden', True), prop('ReadOnly', True)))
    actual = saved.Sheets[0].getCellRangeByName('A3:I12').DataArray
    saved.close(True)
    for i, row in enumerate(expected):
        assert actual[i] == row, (i + 3, actual[i], row)
    csv_path = folder / 'reopened.csv'
    subprocess.run(['ssconvert', folder / 'result.gnumeric', csv_path], check=True)
    with csv_path.open() as stream:
        rows = list(csv.reader(stream))
    for i, row in enumerate(expected):
        want = [str(int(v)) if isinstance(v, float) else v for v in row]
        assert rows[i + 2][:9] == want, (i + 3, rows[i + 2][:9], want)
    print('Calc and Gnumeric independently verified all 90 cells after pivot growth')


steps, = run.build([run.HERE / 'steps.c'])
with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    pipe = 'pipe,name=' + uuid.uuid4().hex
    with subprocess.Popen(['libreoffice', '--headless', '--norestore', '--nofirststartwizard',
                           '-env:UserInstallation=' + (folder / 'profile').as_uri(),
                           f'--accept={pipe};urp;StarOffice.ComponentContext']) as process:
        try:
            desktop = connect(pipe)
            try:
                reference(desktop, folder)
            finally:
                desktop.terminate()
        finally:
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.terminate()
