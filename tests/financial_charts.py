"""ECMA-376 stock and surface series through ODS with unsafe Gnumeric saves blocked."""
from pathlib import Path
import subprocess
import tempfile

import run
from xlsx_drawings import anchor, document

frame = anchor(0, 0, 320, 200, '<graphicFrame><a:graphic><a:graphicData>'
               '<c:chart xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart" r:id="r5"/>'
               '</a:graphicData></a:graphic></graphicFrame>')
tool, = run.build([run.HERE / 'financial_charts.c'])
with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / 'plots.xlsx'
    for kind, tag in enumerate(['stockChart', 'surfaceChart', 'surface3DChart']):
        for count in [3, 4]:
            series = ''.join(f'<ser><idx val="{i}"/><order val="{i}"/>'
                             f'<val><numRef><f>S!${c}$1:${c}$3</f></numRef></val></ser>'
                             for i, c in enumerate('ABCD'[:count]))
            wire = '<wireframe val="1"/>' if kind and count == 3 else ''
            document(path, frame, f'<{tag}>{wire}{series}</{tag}>')
            subprocess.run([tool, path, str(kind), str(count), str(int(bool(kind and not wire)))], check=True)
print('HLC, OHLC and surface series passed XLSX, ODS and Gnumeric refusal checks')
