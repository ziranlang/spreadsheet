"""Custom table style precedence, stripe widths and perimeter changes."""
import pathlib
import subprocess
import tempfile
import zipfile

from omissions import OFFICE, SHEET, relations
from tables import worksheet
import run


def fill(rgb):
    return f'<fill><patternFill><bgColor rgb="FF{rgb}"/></patternFill></fill>'


def write(path, totals):
    rules = [
        ('lastHeaderCell', 1, '<font><i/></font>' + fill('993344')),
        ('headerRow', 1, '<font><b/></font>' + fill('113355') +
         '<border><bottom style="double"><color rgb="FF227799"/></bottom></border>'),
        ('firstColumn', 1, fill('559955') + '<border><horizontal style="double"/></border>'),
        ('firstRowStripe', 2, fill('CCDDFF') + '<border><vertical style="none"/></border>'),
        ('secondRowStripe', 1, fill('FFDDCC')),
        ('firstColumnStripe', 1, '<font><strike/></font>' + fill('CCCCCC')),
        ('totalRow', 1, '<border><top style="medium"/></border>'),
        ('firstTotalCell', 1, '<font><b/></font>'),
        ('wholeTable', 1, '<font><color rgb="FF112233"/></font><border>'
         '<left style="thin"/><right style="thick"/><bottom style="dashed"/>'
         '<vertical style="dotted"/><horizontal style="hair"/></border>'),
    ]
    dxfs = ''.join(f'<dxf>{body}</dxf>' for _, _, body in rules)
    parts = ''.join(f'<tableStyleElement type="{name}" size="{size}" dxfId="{i}"/>'
                    for i, (name, size, _) in enumerate(rules))
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook xmlns="{SHEET}" xmlns:r="{OFFICE}">'
                     '<sheets><sheet name="Data" sheetId="1" r:id="r1"/></sheets></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 'data.xml'),
                                                              ('styles', 'styles.xml')))
        out.writestr('xl/styles.xml', f'<styleSheet xmlns="{SHEET}">'
                     '<fills><fill/><fill><patternFill patternType="solid">'
                     '<fgColor rgb="FFAA11BB"/></patternFill></fill></fills>'
                     '<borders><border/><border><bottom style="thick"/></border></borders>'
                     '<cellXfs><xf/><xf fillId="1" borderId="1"/></cellXfs>'
                     f'<dxfs count="{len(rules)}">{dxfs}</dxfs><tableStyles count="1">'
                     f'<tableStyle name="My &amp; Style" table="1" count="{len(rules)}">'
                     f'{parts}</tableStyle></tableStyles></styleSheet>')
        out.writestr('xl/data.xml', worksheet([[1, 2, 3, 4]] * 4).replace('r="B1"', 'r="B1" s="1"'))
        out.writestr('xl/_rels/data.xml.rels', relations(('table', 'sales.xml')))
        out.writestr('xl/sales.xml', f'<table xmlns="{SHEET}" name="Sales" ref="A1:D4" '
                     f'totalsRowCount="{totals}"><tableColumns count="4">'
                     '<tableColumn name="A"/><tableColumn name="B"/>'
                     '<tableColumn name="C"/><tableColumn name="D"/></tableColumns>'
                     '<tableStyleInfo name="My &amp; Style" showFirstColumn="1" '
                     'showRowStripes="1" showColumnStripes="1"/></table>')


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'table_styles.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / 'custom.xlsx'
        for totals in (0, 1):
            write(path, totals)
            subprocess.run([tool, path, str(totals)], check=True)
