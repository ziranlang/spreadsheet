"""Independent input packages and wire checks for cell text edits."""
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

import run

ODF = 'urn:oasis:names:tc:opendocument:xmlns:'
MIME = 'application/vnd.oasis.opendocument.spreadsheet'


def ods(exe, folder):
    source, saved = folder / 'in.ods', folder / 'out.ods'
    with ZipFile(source, 'w') as z:
        z.writestr('mimetype', MIME)
        z.writestr('META-INF/manifest.xml', f'''<manifest:manifest
          xmlns:manifest="{ODF}manifest:1.0" manifest:version="1.3">
          <manifest:file-entry manifest:full-path="/" manifest:media-type="{MIME}"/>
          <manifest:file-entry manifest:full-path="content.xml" manifest:media-type="text/xml"/>
        </manifest:manifest>''')
        z.writestr('content.xml', f'''<office:document-content office:version="1.3"
          xmlns:office="{ODF}office:1.0" xmlns:table="{ODF}table:1.0" xmlns:text="{ODF}text:1.0">
          <office:body><office:spreadsheet><table:table table:name="Text"><table:table-row>
          <table:table-cell office:value-type="string"><text:p><text:tab/> A<text:s text:c="9"/>B</text:p></table:table-cell>
          </table:table-row></table:table></office:spreadsheet></office:body></office:document-content>''')
    subprocess.run([exe, source, saved, '\t A' + ' ' * 9 + 'B', '\t Z  &'], check=True)
    with ZipFile(saved) as z:
        root = ET.fromstring(z.read('content.xml'))
    ns = {'t': ODF + 'text:1.0', 'a': ODF + 'table:1.0'}
    p = root.findall('.//a:table-cell/t:p', ns)[1]
    assert [node.tag for node in p] == ['{' + ns['t'] + '}' + tag for tag in ('tab', 's', 's')]
    assert p[1].tail == 'Z' and p[2].get('{' + ns['t'] + '}c') == '2' and p[2].tail == '&'
    print('ODS reader and writer passed')


if __name__ == '__main__':
    exe, = run.build([run.HERE / 'cell_text.c'])
    with tempfile.TemporaryDirectory() as tmp:
        ods(exe, Path(tmp))
