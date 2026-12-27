"""ECMA-376 part 1 §18.10, synthetic filtered report with two measures."""
import subprocess
import zipfile

from omissions import OFFICE, SHEET, relations

# The saved rows contain North Jan/Feb, North subtotal, South Feb, South
# subtotal and the grand total. Columns B and C are sum and count of Sales.
CASES = [
    ('"Total",A3', '60'),
    ('"Orders",A3', '3'),
    ('"Sales",A3', '#REF!'),  # Both measures use the same source field.
    ('"Total",A3,"Region","North"', '30'),
    ('"Orders",A3,"Region","North"', '2'),
    ('"Total",A3,"Region","North","Month","Feb"', '20'),
    ('"Total",A3,"Channel","Online"', '60'),
    ('"Total",A3,"Channel","Retail"', '#REF!'),
    ('"Orders",A3,"Month","Feb","Region","South","Channel","Online"', '1'),
    ('"Total",A3,"Region","South","Month","Jan"', '#REF!'),
    ('"Total",A3,"Month","Jan"', '#REF!'),  # No visible total over regions.
    ('"Total",A3,"Channel","Online","Channel","Online"', '#REF!'),
]


def cell(ref, value):
    if isinstance(value, str):
        return f'<c r="{ref}" t="inlineStr"><is><t>{value}</t></is></c>'
    return f'<c r="{ref}"><v>{value}</v></c>'


def write_report(path, tabular=False):
    spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    grid = [('Channel', 'Online'), (), ('Region', 'Total', 'Orders'), ('First', 10, 1),
            ('Second', 20, 1), ('North total', 30, 2), ('Second', 30, 1),
            ('South total', 30, 1), ('Overall', 60, 3)]
    if tabular:
        grid = [grid[0], (), ('Region', 'Month', 'Total', 'Orders'),
                ('North', 'Jan', 10, 1), ('North', 'Feb', 20, 1),
                ('North total', None, 30, 2), ('South', 'Feb', 30, 1),
                ('South total', None, 30, 1), ('Overall', 'All months', 60, 3)]
    source = [('Region', 'Date', 'Sales', 'Channel'), ('North', '2026-01-01', 10, 'Online'),
              ('North', '2026-02-01', 20, 'Online'), ('South', '2026-02-01', 30, 'Online'),
              ('South', '2026-01-01', 50, 'Retail')]
    rows = []
    for i, (args, _) in enumerate(CASES, 1):
        values = ''.join(cell(f'{c}{i}', v) for columns, data in [('ABCD', grid), ('FGHI', source)]
                         if i <= len(data) for c, v in zip(columns, data[i - 1]) if v is not None)
        rows.append(f'<row r="{i}">{values}<c r="P{i}"><f>GETPIVOTDATA({args})</f></c></row>')
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><sheets><sheet name="S" sheetId="1" '
                     'r:id="r1"/></sheets><pivotCaches><pivotCache cacheId="1" r:id="r2"/>'
                     '</pivotCaches></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml'),
                     ('pivotCacheDefinition', 'cache.xml')))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetData>{"".join(rows)}</sheetData></worksheet>')
        out.writestr('xl/_rels/s.xml.rels', relations(('pivotTable', 'p.xml')))
        out.writestr('xl/_rels/p.xml.rels', relations(('pivotCacheDefinition', 'cache.xml')))
        out.writestr('xl/cache.xml', f'''<pivotCacheDefinition {spaces} saveData="0">
          <cacheSource type="worksheet"><worksheetSource ref="F1:I5" sheet="S"/></cacheSource>
          <cacheFields count="4">
            <cacheField name="Region"><sharedItems><s v="North"/><s v="South"/></sharedItems></cacheField>
            <cacheField name="Date"><sharedItems><d v="2026-01-01T00:00:00"/>
              <d v="2026-02-01T00:00:00"/></sharedItems><fieldGroup base="1">
              <rangePr groupBy="months" startDate="2026-01-01T00:00:00" endDate="2026-02-28T00:00:00"/>
              <groupItems><s v="Jan"/><s v="Feb"/></groupItems></fieldGroup></cacheField>
            <cacheField name="Sales"/>
            <cacheField name="Channel"><sharedItems><s v="Online"/><s v="Retail"/></sharedItems></cacheField>
          </cacheFields></pivotCacheDefinition>''')
        out.writestr('xl/p.xml', f'''<pivotTableDefinition {spaces} name="Report" cacheId="1" dataCaption="Values">
          <location ref="A3:{"D" if tabular else "C"}9" firstHeaderRow="1" firstDataRow="1" firstDataCol="{2 if tabular else 1}"/>
          <pivotFields count="4">
            <pivotField axis="axisRow"><items><item x="0"/><item x="1"/></items></pivotField>
            <pivotField name="Month" axis="axisRow"><items><item x="0"/><item x="1"/></items></pivotField>
            <pivotField dataField="1"/>
            <pivotField axis="axisPage"><items><item x="1"/><item x="0"/></items></pivotField>
          </pivotFields>
          <rowFields count="2"><field x="0"/><field x="1"/></rowFields>
          <rowItems count="6"><i><x/><x/></i><i r="1"><x v="1"/></i><i t="default"><x/></i>
            <i><x v="1"/><x v="1"/></i><i t="default"><x v="1"/></i><i t="grand"><x/></i></rowItems>
          <colFields count="1"><field x="-2"/></colFields>
          <colItems count="2"><i><x/></i><i i="1"><x v="1"/></i></colItems>
          <pageFields count="1"><pageField fld="3" item="1"/></pageFields>
          <dataFields count="2"><dataField name="Total" fld="2" subtotal="sum"/>
            <dataField name="Orders" fld="2" subtotal="count"/></dataFields>
        </pivotTableDefinition>''')


def check_report(folder, steps):
    path = folder / 'report.xlsx'
    write_report(path)
    checks = ''.join(f'P{i}\t{value}\n' for i, (_, value) in enumerate(CASES, 1))
    script = path.with_suffix('.txt')
    text = f'open {path.name}\n' + checks
    for _ in range(3):
        text += 'refuse gnumeric\nsave ods\n' + checks + 'set B5\t26\nP6\t26\nundo\nP6\t20\n'
    text += """set H3	37
B5	37
B6	47
B9	77
P6	37
P1	77
P2	3
P4	47
P7	77
P8	#REF!
set H5	999
P1	77
set I3	Retail
P1	40
P2	2
P4	10
P6	#REF!
undo
save ods
P1	77
set H3\t
P1	40
P2	2
undo
set G3	2026-01-20
B4	47
C4	2
P6	#REF!
P1	77
refuse gnumeric
save ods
P1	77
set H2	15
B4	52
P1	82
P2	3
"""
    script.write_text(text)
    subprocess.run([steps, script], check=True)


def check_modes(folder, steps, tool):
    original = folder / 'report.xlsx'
    write_report(original)
    path = folder / 'modes.xlsx'

    def verify(changes, checks, warning=False):
        with zipfile.ZipFile(original) as src, zipfile.ZipFile(path, 'w') as out:
            for name in src.namelist():
                text = src.read(name).decode()
                for part, before, after in changes:
                    if name == 'xl/' + part + '.xml':
                        assert before in text, before
                        text = text.replace(before, after)
                out.writestr(name, text)
        assert subprocess.check_output([tool, path, '--omissions']) == (b'pivotTable\n' if warning else b'')
        script = path.with_suffix('.txt')
        script.write_text(f'open {path.name}\nsave ods\nset H3\t40\n' + checks)
        subprocess.run([steps, script], check=True)

    for kind, value in [('avg', 25), ('sum', 50), ('count', 2), ('countA', 2), ('min', 10),
                        ('max', 40), ('product', 400), ('stdDevP', 15), ('var', 450), ('varP', 225)]:
        verify([('p', 't="default"', f't="{kind}"')],
               f'B6\t{value}\nC6\t{value}\nB9\t80\nC9\t3\n')

    def filtered(attrs, body='', field=0):
        return [('p', '</pivotTableDefinition>',
                 f'<filters><filter fld="{field}" {attrs}>{body}</filter></filters></pivotTableDefinition>')]

    verify(filtered('type="captionBeginsWith" stringValue1="nO"'), 'B9\t50\nC9\t2\n')
    body = ('<autoFilter><filterColumn colId="0"><customFilters>'
            '<customFilter operator="greaterThan" val="45"/></customFilters></filterColumn></autoFilter>')
    verify(filtered('type="valueGreaterThan" iMeasureFld="0"', body),
           'B9\t50\nC9\t2\nset H4\t60\nB9\t110\nset H3\t20\nB9\t60\n')
    verify(filtered('type="dateNewerThan"', body.replace('45', '2026-01-15'), 1), 'B9\t70\nC9\t2\n')
    verify(filtered('type="count" iMeasureFld="0"', '<autoFilter><filterColumn colId="0"><top10 val="1"/></filterColumn></autoFilter>'),
           'B9\t50\nset H4\t60\nB9\t60\nset H3\t50\nB9\t120\n')
    def ranking(kind, value, extra=''):
        return filtered(f'type="{kind}" iMeasureFld="0"',
                        f'<autoFilter><filterColumn colId="0"><top10 val="{value}" {extra} '
                        'filterVal="999"/></filterColumn></autoFilter>')

    # After the edit North contributes 50/80. Include the item crossing the
    # target, recompute after edits, and keep every tie at the cutoff.
    verify(ranking('percent', 62.5, 'percent="1"'),
           'B9\t50\nset H4\t40\nB9\t90\nrefuse gnumeric\nsave ods\nset H4\t100\nB9\t100\n')
    verify(ranking('percent', 40, 'top="0"'), 'B9\t80\nset H4\t20\nB9\t70\n')
    verify(ranking('sum', 50.5), 'B9\t80\nset H3\t41\nB9\t51\n')
    verify(ranking('sum', 30, 'top="0"'), 'B9\t30\nset H4\t50\nB9\t100\n')
    verify(ranking('percent', 101), 'B9\t60\n', True)
    # Region by sum and Month by count must both qualify independently.
    second = ('<filter fld="1" type="count" iMeasureFld="1"><autoFilter>'
              '<filterColumn colId="0"><top10 val="1"/></filterColumn></autoFilter></filter>')
    verify(ranking('count', 1) + [('p', '</filters>', second + '</filters>')],
           'B9\t40\nC9\t1\nset H4\t60\nB9\t60\nundo\nB9\t40\n')
    verify(filtered('type="valueGreaterThan" iMeasureFld="0"', body) +
           [('p', '</filters>', second + '</filters>')], 'B9\t40\nset H4\t60\nB9\t100\n')

    # steps.c fixes the clock at noon on Friday 15 May 2026.
    spring = [(part, old, new) for part in ('cache', 's') for old, new in
              [('2026-01-01', '2026-04-01'), ('2026-02-01', '2026-05-15')]]
    spring.append(('cache', '2026-02-28', '2026-05-31'))
    for period, expected in [('M5', 70), ('Q2', 80), ('today', 70), ('thisWeek', 70),
                             ('lastMonth', 10), ('thisYear', 80), ('yearToDate', 80)]:
        dynamic = (f'<autoFilter><filterColumn colId="0"><dynamicFilter type="{period}" '
                   'val="1" maxVal="2"/></filterColumn></autoFilter>')
        verify(spring + filtered(f'type="{period}"', dynamic, 1), f'B9\t{expected}\n')
    verify(spring + filtered('type="thisWeek"', field=1),
           'set G3\t2026-05-10\nB9\t70\nset G3\t2026-05-17\nB9\t30\n')
    verify(spring + filtered('type="yearToDate"', field=1), 'set G3\t2026-05-16\nB9\t40\n')
    verify([('p', '<pivotField axis="axisRow">', '<pivotField axis="axisRow" autoShow="1" topAutoShow="0" itemPageCount="1" rankBy="0">')], 'B9\t30\n')
    verify(filtered('type="unknown"'), 'B9\t60\n', True)
    verify([('cache', 'groupBy="months"', 'groupBy="quarters"'),
            ('cache', '2026-02', '2026-04'), ('s', '2026-02', '2026-04')], 'B5\t40\nB9\t80\n')
    verify([('cache', 'groupBy="months"', 'groupBy="days" groupInterval="31"')], 'B5\t40\nB9\t80\n')
    verify([('cache', 'groupBy="months"', 'groupBy="years"'),
            ('cache', '2026-02', '2027-02'), ('s', '2026-02', '2027-02')], 'B5\t40\nB9\t80\n')
    verify([('cache', '<rangePr groupBy="months"', '<rangePr startNum="0" endNum="19" groupInterval="10"'),
            ('s', 't="inlineStr"><is><t>2026-01-01</t></is>', '><v>9</v>'),
            ('s', 't="inlineStr"><is><t>2026-02-01</t></is>', '><v>10</v>')],
           'B5\t40\nB9\t80\nset G3\t8\nB4\t50\n')
    derived = ('<cacheField databaseField="0" name="Area"><fieldGroup base="0">'
               '<discretePr><x v="1"/><x v="0"/></discretePr><groupItems><s v="S"/><s v="N"/>'
               '</groupItems></fieldGroup></cacheField>')
    verify([('cache', '</cacheFields>', derived + '</cacheFields>'),
            ('p', '</pivotFields>', '<pivotField><items><item x="1"/><item x="0"/></items></pivotField></pivotFields>'),
            ('p', '<field x="0"/>', '<field x="4"/>')], 'B6\t50\nB8\t30\nB9\t80\n')

    # Selecting Online adds South/Jan to an existing sibling group. Both
    # measures and the saved subtotal labels must follow the new detail.
    verify([], 'set I5\tOnline\nA8\tJan\nB8\t50\nC8\t1\nA9\tSouth total\nB9\t80\n'
           'A10\tOverall\nB10\t130\nP10\t50\nP1\t130\nundo\nP10\t#REF!\nA9\tOverall\n'
           'A10\t\nset I5\tOnline\nrefuse gnumeric\nsave ods\nP10\t50\nset H5\t55\nP10\t55\n'
           'B9\t85\nsave ods\nP1\t135\nset H4\t20\nB9\t75\nB10\t125\n')
    for obstacle in ('A10\tkeep', 'C10\t=1+1', 'A8\t=1+1'):
        verify([], f'set {obstacle}\nset I5\tOnline\nB9\t80\nP10\t#REF!\nB10\t\n' +
               obstacle.replace('=1+1', '2') + '\n')

    # Two row labels, a grouped leaf, and two measures on the other axis.
    # Inserting before a subtotal must clear its old outer caption and move
    # both grand-total labels, including a nonempty second lane.
    write_report(original, tabular=True)
    verify([], 'set I5\tOnline\nomissions\nA8\t\nB8\tJan\nC8\t50\nD8\t1\n'
           'A9\tSouth total\nB9\t\nC9\t80\nA10\tOverall\nB10\tAll months\n'
           'P10\t50\nrefuse xlsx\nundo\nP10\t#REF!\nB9\tAll months\nB10\t\n'
           'set I5\tOnline\nrefuse gnumeric\nsave ods\nset H5\t55\nP10\t55\nC9\t85\n'
           'save ods\nset H5\t65\nP10\t65\nC10\t145\nrefuse xlsx\n')
    for obstacle in ('B10\tkeep', 'D10\t=1+1', 'B8\t=1+1'):
        verify([], f'set {obstacle}\nset I5\tOnline\nomissions\tpivotTable\n'
               'A8\tSouth total\nB9\tAll months\nP10\t#REF!\nC10\t\nrefuse xlsx\n' +
               obstacle.replace('=1+1', '2') + '\n')
    # Calc can encode a custom subtotal as default on the axis, with the
    # actual function on the parent field. It overrides both measures.
    parent = '<pivotField axis="axisRow"><items><item x="0"/><item x="1"/>'
    verify([('p', parent, parent + '<item t="avg"/>')],
           'C6\t25\nD6\t25\nC8\t30\nC9\t80\nD9\t3\nrefuse gnumeric\nsave ods\nset H3\t50\nC6\t30\n')
    # Declaring two custom functions but storing just one default entry per
    # parent is ambiguous. Preserve the original report and refuse Excel edits.
    verify([('p', parent, parent + '<item t="sum"/><item t="avg"/>')],
           'C6\t30\nC9\t60\nrefuse xlsx\n', True)

    from pivots import write_book
    write_book(original, reverse=True)
    script = original.with_suffix('.txt')
    script.write_text(f'open {original.name}\nP11\t#REF!\nset R3\tWest\nA4\tWest\n'
                      'C4\t20\nA5\tGrand Total\nP11\t20\nD5\t100\nset S3\tWater\n'
                      'D1\tWater\nE1\tGrand Total\nD4\t20\nE5\t100\nP11\t20\n'
                      'save ods\nset T3\t25\nP11\t25\nD4\t25\nE5\t105\nrefuse gnumeric\nsave ods\n'
                      'set T3\t30\nE5\t110\nP11\t30\nset R2\t123\nA5\t123\nE6\t110\n'
                      'save ods\nset T2\t15\nB5\t15\nE6\t115\n')
    subprocess.run([steps, script], check=True)

    # Explicit average across regions and sum across products conflict only
    # where the two subtotal entries meet. Matching functions still compute.
    for column, expected, subtotal in [('sum', '', '50'), ('avg', '30', '25')]:
        with zipfile.ZipFile(original) as src, zipfile.ZipFile(path, 'w') as out:
            for name in src.namelist():
                data = src.read(name)
                if name == 'xl/p1.xml':
                    for kind in ('avg', column):
                        data = data.replace(b'<i t="grand"><x/></i>', f'<i t="{kind}"/>'.encode(), 1)
                out.writestr(name, data)
        script.write_text(f'open {path.name}\nset T3\t40\nC2\t40\nB4\t20\nC4\t40\n'
                          f'D2\t{subtotal}\nD4\t{expected}\nsave ods\nD4\t{expected}\n')
        subprocess.run([steps, script], check=True)
