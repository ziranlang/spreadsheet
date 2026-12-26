"""Synthetic OOXML conditional overlays, including disjoint ranges."""
import pathlib
import subprocess
import tempfile
import zipfile

import hostile
import run

body = '<sheetData>' + ''.join(
    f'<row r="{i}"><c r="A{i}"><v>{x}</v></c>'
    + ('<c r="B1"><v>500</v></c>' if i == 1 else '') + '</row>'
    for i, x in enumerate([-10, 0, 10, 500, 20], 1)
) + '''</sheetData><conditionalFormatting sqref="A1:A3 A5">
<cfRule type="colorScale" priority="3"><colorScale>
<cfvo type="min"/><cfvo type="percentile" val="50"/><cfvo type="max"/>
<color rgb="FFFF0000"/><color rgb="FF00FF00"/><color rgb="FF0000FF"/>
</colorScale></cfRule>
<cfRule type="dataBar" priority="2"><dataBar minLength="0" maxLength="100" showValue="0">
<cfvo type="min"/><cfvo type="max"/><color rgb="FF012345"/>
</dataBar></cfRule>
<cfRule type="iconSet" priority="1"><iconSet iconSet="3Flags" reverse="1">
<cfvo type="percent" val="0"/><cfvo type="num" val="0" gte="0"/><cfvo type="percent" val="75"/>
</iconSet></cfRule></conditionalFormatting>
<conditionalFormatting sqref="A4">
<cfRule type="colorScale" priority="4"><colorScale>
<cfvo type="num" val="0"/><cfvo type="formula" val="$B$1"/>
<cfvo type="formula" val="2*$B$1"/>
<color rgb="FFFF0000"/><color rgb="FF00FF00"/><color rgb="FF0000FF"/>
</colorScale></cfRule>
<cfRule type="dataBar" priority="5"><dataBar minLength="0" maxLength="100">
<cfvo type="formula" val="=0"/><cfvo type="formula" val="SUM(S!$B$1,S!$B$1)"/>
<color rgb="FF012345"/></dataBar></cfRule>
<cfRule type="iconSet" priority="6"><iconSet iconSet="3Flags">
<cfvo type="num" val="0"/><cfvo type="formula" val="$B$1"/>
<cfvo type="formula" val="IF($B$1&lt;1,1,$B$1*2)" gte="0"/>
</iconSet></cfRule></conditionalFormatting>'''

if __name__ == '__main__':
    tool, = run.build([run.HERE / 'visuals.c'])
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / 'visuals.xlsx'
        with zipfile.ZipFile(path, 'w') as archive:
            for name, content in hostile.xlsx(body).items():
                archive.writestr(name, content)
        subprocess.run([tool, path], check=True)
