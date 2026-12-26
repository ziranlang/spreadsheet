"""Synthetic ECMA-376 autoFilter imports and repeated document saves."""
import gzip
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from omissions import OFFICE, SHEET, relations, check
import run


def column(index, body):
    return f'<filterColumn colId="{index}">{body}</filterColumn>'


def filters(body):
    return f'<autoFilter ref="C3:H8">{body}</autoFilter>'


def round_trip(tool, directory, body, expected, warning=False):
    path = directory / 'input.xlsx'
    spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    with zipfile.ZipFile(path, 'w') as out:
        out.writestr('_rels/.rels', relations(('officeDocument', 'xl/workbook.xml')))
        out.writestr('xl/workbook.xml', f'<workbook {spaces}><bookViews><workbookView/></bookViews><sheets>'
                     '<sheet name="S" sheetId="1" r:id="r1"/></sheets></workbook>')
        out.writestr('xl/_rels/workbook.xml.rels', relations(('worksheet', 's.xml')))
        out.writestr('xl/s.xml', f'<worksheet {spaces}><sheetViews><sheetView workbookViewId="0"/>'
                     f'</sheetViews><sheetData/>{filters(body)}</worksheet>')
    warnings = subprocess.check_output([tool, path, '--omissions'], text=True).splitlines()
    assert warnings == (['filterCriteria'] if warning else []), warnings
    for first in ('gnumeric', 'ods'):
        source = path
        for i, fmt in enumerate((first, 'gnumeric', 'ods', 'gnumeric')):
            saved = directory / f'save{i}.{fmt}'
            subprocess.check_output([tool, source, saved, fmt])
            if fmt == 'gnumeric':
                root = ET.fromstring(gzip.decompress(saved.read_bytes()))
                area, = root.findall('.//{*}Filter')
                assert area.get('Area') == 'C3:H8'
                actual = [field.attrib for field in area.findall('{*}Field')]
                assert actual == expected, (first, i, actual, expected)
            source = saved


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    pair = column(1, '<customFilters and="1"><customFilter operator="greaterThanOrEqual" '
                     'val="-2"/><customFilter operator="lessThan" val="5.5"/></customFilters>')
    bounds = dict(Index='1', Type='expr', Op0='gte', Value0='40', ValueType0='-2',
                  Op1='lt', Value1='40', ValueType1='5.5', IsAnd='1')
    body = (column(0, '<filters><filter val="A&amp;B"/><filter val="Z"/></filters>') + pair
            + column(2, '<filters blank="true"/>') + column(3, '<top10 val="4"/>')
            + column(4, '<top10 top="0" percent="1" val="25"/>')
            + column(5, '<customFilters><customFilter val="abc*"/></customFilters>'))
    with tempfile.TemporaryDirectory() as folder:
        round_trip(tool, Path(folder), column(0, ''), [])
        round_trip(tool, Path(folder), body, [
            dict(Index='0', Type='expr', Op0='eq', Value0='60', ValueType0='A&B',
                 Op1='eq', Value1='60', ValueType1='Z', IsAnd='0'), bounds,
            dict(Index='2', Type='blanks'),
            dict(Index='3', Type='bucket', top='1', items='1', rel_range='1', count='4'),
            dict(Index='4', Type='bucket', top='0', items='0', rel_range='0', count='25'),
            dict(Index='5', Type='expr', Op0='eq', Value0='60', ValueType0='abc*')])
        round_trip(tool, Path(folder), pair, [bounds])
        round_trip(tool, Path(folder), column(0, '<filters><filter val="x"/>'
                   '<dateGroupItem year="2026"/></filters>') + pair, [bounds], True)
    for item in ('<dynamicFilter type="today"/>', '<colorFilter/>', '<iconFilter/>',
                 '<filters blank="1"><filter val="x"/></filters>',
                 '<filters><filter val="1"/><filter val="2"/><filter val="3"/></filters>',
                 '<customFilters><customFilter operator="unknown" val="3"/></customFilters>',
                 '<filters><filter/></filters>', '<top10 val="-1"/>'):
        check(tool, filters(column(0, item)), ['filterCriteria'])
    check(tool, filters(column(6, '<filters blank="1"/>')), ['filterCriteria'])
    print('Filter import, omissions and repeated Gnumeric/ODS saves passed')
