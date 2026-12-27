"""Synthetic calendar and visual filter cases. Day 45292 is January 1, 2024."""
from pathlib import Path
import subprocess
import tempfile
import zipfile

import hostile
import run
from omissions import OFFICE, SHEET

icons = ('<iconSet iconSet="3Flags"><cfvo type="num" val="0"/>'
         '<cfvo type="num" val="5"/><cfvo type="num" val="10"/></iconSet>')
colors = ('<colorScale><cfvo type="num" val="0"/><cfvo type="num" val="10"/>'
          '<color rgb="FF0000FF"/><color rgb="FFFF0000"/></colorScale>')
styles = (f'<styleSheet xmlns="{SHEET}"><dxfs count="1"><dxf><fill>'
          '<patternFill><bgColor rgb="FFFF0000"/></patternFill></fill></dxf></dxfs></styleSheet>')


def check(tool, path, rule, start, edit, conditional='', epoch=False):
    body = (f'<sheetData><row r="2"><c r="A2"><v>{start}</v></c></row>'
            '<row r="3"><c r="A3"><v>5</v></c></row></sheetData>'
            f'<autoFilter ref="A1:A3"><filterColumn colId="0">{rule}</filterColumn></autoFilter>')
    if conditional:
        kind = 'iconSet' if conditional == icons else 'colorScale'
        body += (f'<conditionalFormatting sqref="A2:A3"><cfRule type="{kind}" priority="1">'
                 f'{conditional}</cfRule></conditionalFormatting>')
    parts = hostile.xlsx(body)
    if epoch:
        parts['xl/workbook.xml'] = parts['xl/workbook.xml'].replace('<sheets>', '<workbookPr date1904="1"/><sheets>')
    parts['xl/_rels/workbook.xml.rels'] = parts['xl/_rels/workbook.xml.rels'].replace(
        '</Relationships>', f'<Relationship Id="r3" Type="{OFFICE}/styles" Target="styles.xml"/></Relationships>')
    parts['xl/styles.xml'] = styles
    with zipfile.ZipFile(path, 'w') as out:
        for name, data in parts.items():
            out.writestr(name, data)
    subprocess.run([tool, path, str(edit), str(start)], check=True)


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'filter_modes.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'filter.xlsx'
        for epoch in (False, True):
            day = 45292 - (1462 if epoch else 0)
            check(tool, path, '<filters blank="1"><dateGroupItem year="2024" month="1" '
                  'dateTimeGrouping="month"/><filter val="42"/></filters>', day, day + 31, epoch=epoch)
            check(tool, path, '<filters><dateGroupItem year="2024" month="1" day="1" hour="12" '
                  'dateTimeGrouping="hour"/></filters>', day + 0.5, day + 0.625, epoch=epoch)
            for kind, delta in [('today', 1), ('thisWeek', 7), ('thisMonth', 31),
                                ('thisQuarter', 91), ('thisYear', 366), ('yearToDate', 1),
                                ('M1', 31), ('Q1', 91)]:
                check(tool, path, f'<dynamicFilter type="{kind}"/>', day, day + delta, epoch=epoch)
        check(tool, path, '<dynamicFilter type="aboveAverage"/>', 10, 2)
        check(tool, path, '<dynamicFilter type="belowAverage"/>', 2, 10)
        check(tool, path, '<iconFilter iconSet="3Flags" iconId="2"/>', 10, 0, icons)
        check(tool, path, '<colorFilter dxfId="0"/>', 10, 0, colors)
    print('24 date, dynamic, icon and color filters passed with edits and ODS saves and Gnumeric refusal')
